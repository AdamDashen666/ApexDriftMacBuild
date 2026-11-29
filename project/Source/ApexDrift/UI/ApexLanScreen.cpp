#include "UI/ApexLanScreen.h"
#include "UI/ApexMenuScreens.h"
#include "Core/ApexDriftPlayerController.h"
#include "Core/ApexDriftSaveGame.h"
#include "Core/ApexMapRegistry.h"
#include "Net/ApexNetSession.h"
#include "Vehicle/ApexCarRegistry.h"

using namespace ApexUI;

namespace ApexLanUI
{
	int32 MapIdx(const FString& Id)
	{
		const TArray<FApexMapInfo>& M = FApexMapRegistry::GetMaps();
		for (int32 i = 0; i < M.Num(); ++i) if (M[i].Id.ToString() == Id) return i;
		return 0;
	}
	const FApexMapInfo& MapOf(int32 i) { return FApexMapRegistry::GetMaps()[FApexMapRegistry::ClampIndex(i)]; }
	FString MapName(const FString& Id) { return MapOf(MapIdx(Id)).NameZh; }
	FString CarName(const FString& Id)
	{
		for (int32 i = 0; i < FApexCarRegistry::Num(); ++i) if (FApexCarRegistry::Get(i).Id.ToString() == Id) return FApexCarRegistry::Get(i).Name;
		return Id;
	}
	FString PlatName(const FString& P)
	{
		if (P == TEXT("win")) return TEXT("Windows");
		if (P == TEXT("mac")) return TEXT("Mac");
		if (P == TEXT("ios")) return TEXT("iPhone");
		if (P == TEXT("android")) return TEXT("安卓");
		return P;
	}
	FString ModeName(const FString& M) { return M == TEXT("free") ? FString(TEXT("自由驾驶")) : FString(TEXT("竞速 3 圈")); }
	FString Ms(int32 V)
	{
		if (V < 0) return TEXT("—");
		const int32 Cs = V / 10;
		return FString::Printf(TEXT("%d:%02d.%02d"), Cs / 6000, (Cs / 100) % 60, Cs % 100);
	}
}

using namespace ApexLanUI;

UApexNetSession* SApexLanScreen::Net() const
{
	return PC.IsValid() ? UApexNetSession::Get(PC.Get()) : nullptr;
}

SApexLanScreen::EView SApexLanScreen::CurrentView() const
{
	const UApexNetSession* N = Net();
	if (!N) return EView::Browse;
	if (N->IsJoining()) return EView::Joining;
	if (N->IsActive()) return N->GetRoom().Phase == EApexNetPhase::Lobby ? EView::Room : EView::InGame;
	return EView::Browse;
}

FLinearColor SApexLanScreen::AccentColor() const
{
	const UApexNetSession* N = Net();
	if (N && N->IsActive()) return MapAccent(MapIdx(N->GetRoom().Map));
	return MapAccent(PC.IsValid() ? PC->GetCurrentMapIndex() : 0);
}

void SApexLanScreen::ShowMessage(const FString& Text)
{
	if (Text.IsEmpty()) return;
	Message = Text;
	Modal = EModal::Message;
	FocusId = IdMsgOk;
}

void SApexLanScreen::OnShown()
{
	if (Modal == EModal::Text) Modal = EModal::None;
}

int32 SApexLanScreen::DefaultFocus() const
{
	switch (Modal)
	{
	case EModal::Create: return IdCConfirm;
	case EModal::Text: return IdTextOk;
	case EModal::Message: return IdMsgOk;
	default: break;
	}
	switch (CurrentView())
	{
	case EView::Joining: return IdJoinCancel;
	case EView::Room: return IdStartReady;
	case EView::InGame:
	{
		const UApexNetSession* N = Net();
		return (N && N->IsHost() && N->GetRoom().Phase == EApexNetPhase::Results) ? IdReturnRoom : IdLeave2;
	}
	default:
	{
		const UApexNetSession* N = Net();
		return (N && N->GetRooms().Num() > 0) ? IdRoom0 : IdCreate;
	}
	}
}

bool SApexLanScreen::BlocksMouse(const FVector2f& P) const
{
	return true;
}

FApexRect SApexLanScreen::RoomRow(const FVector2f& S, int32 i) const
{
	return FApexRect(X0(S), 196.0f + i * 82.0f, FMath::Min(1000.0f, S.X - X0(S) - 560.0f), 72.0f);
}

FApexRect SApexLanScreen::SideButton(const FVector2f& S, int32 i) const
{
	const float X = RoomRow(S, 0).R() + 60.0f;
	const float W = FMath::Min(430.0f, S.X - X - 60.0f);
	return i == 0 ? FApexRect(X, 196.0f, W, 84.0f) : FApexRect(X, 300.0f + (i - 1) * 72.0f, W, 58.0f);
}

void SApexLanScreen::BuildItems(const FVector2f& S)
{
	UApexNetSession* N = Net();
	const float CX = S.X * 0.5f;
	if (Modal == EModal::Message)
	{
		Put(IdMsgOk, FApexRect(CX - 130.0f, S.Y * 0.5f + 70.0f, 260.0f, 58.0f));
		return;
	}
	if (Modal == EModal::Text)
	{
		Put(IdTextCancel, FApexRect(CX - 280.0f, S.Y * 0.5f + 90.0f, 260.0f, 58.0f));
		Put(IdTextOk, FApexRect(CX + 20.0f, S.Y * 0.5f + 90.0f, 260.0f, 58.0f));
		return;
	}
	if (Modal == EModal::Create)
	{
		const float PX = CX - 620.0f, PY = S.Y * 0.5f - 330.0f;
		Put(IdCMode0, FApexRect(PX + 60.0f, PY + 140.0f, 300.0f, 64.0f), !bCFree);
		Put(IdCMode0 + 1, FApexRect(PX + 380.0f, PY + 140.0f, 300.0f, 64.0f), bCFree);
		const int32 NMap = FApexMapRegistry::NumMaps();
		const float CW = (1120.0f - 18.0f * (NMap - 1)) / NMap;
		for (int32 i = 0; i < NMap; ++i)
		{
			const bool bOk = bCFree || !MapOf(i).bFreeRoam;
			Put(IdCMap0 + i, FApexRect(PX + 60.0f + i * (CW + 18.0f), PY + 250.0f, CW, 170.0f), CMap == i, bOk);
		}
		for (int32 i = 0; i < 3; ++i)
		{
			Put(IdCWeather0 + i, FApexRect(PX + 60.0f + i * 250.0f, PY + 466.0f, 236.0f, 54.0f), CWeather == i);
		}
		Put(IdCCancel, FApexRect(PX + 1240.0f - 60.0f - 600.0f, PY + 566.0f, 260.0f, 64.0f));
		Put(IdCConfirm, FApexRect(PX + 1240.0f - 60.0f - 320.0f, PY + 566.0f, 320.0f, 64.0f));
		return;
	}
	switch (CurrentView())
	{
	case EView::Joining:
		Put(IdJoinCancel, FApexRect(CX - 130.0f, S.Y * 0.5f + 60.0f, 260.0f, 58.0f));
		break;
	case EView::Browse:
	{
		const int32 NR = N ? FMath::Min(N->GetRooms().Num(), 7) : 0;
		for (int32 i = 0; i < NR; ++i) Put(IdRoom0 + i, RoomRow(S, i));
		Put(IdCreate, SideButton(S, 0));
		Put(IdManual, SideButton(S, 1));
		Put(IdName, SideButton(S, 2));
		Put(IdBack, SideButton(S, 3));
		break;
	}
	case EView::Room:
	{
		const bool bHost = N && N->IsHost();
		const FApexRect B0 = SideButton(S, 0);
		const float X = B0.X, W = B0.W;
		if (bHost)
		{
			Put(IdMapPrev, FApexRect(X, 386.0f, 64.0f, 52.0f));
			Put(IdMapNext, FApexRect(X + W - 64.0f, 386.0f, 64.0f, 52.0f));
			Put(IdModeToggle, FApexRect(X, 450.0f, W, 52.0f));
			for (int32 i = 0; i < 3; ++i) Put(IdWeather0 + i, FApexRect(X + i * (W / 3.0f), 514.0f, W / 3.0f - 10.0f, 48.0f), N->GetRoom().Weather == i);
		}
		Put(IdCarPrev, FApexRect(X, 610.0f, 64.0f, 52.0f));
		Put(IdCarNext, FApexRect(X + W - 64.0f, 610.0f, 64.0f, 52.0f));
		Put(IdStartReady, FApexRect(X, 700.0f, W, 84.0f), !bHost && N && N->IsReady());
		Put(IdLeave, FApexRect(X, 800.0f, W, 58.0f));
		break;
	}
	case EView::InGame:
	{
		const FApexRect Panel(CX - 600.0f, 150.0f, 1200.0f, 800.0f);
		if (N && N->IsHost() && N->GetRoom().Phase == EApexNetPhase::Results)
		{
			Put(IdReturnRoom, FApexRect(Panel.R() - 340.0f, Panel.B() - 92.0f, 300.0f, 64.0f));
		}
		Put(IdLeave2, FApexRect(Panel.X + 40.0f, Panel.B() - 86.0f, 240.0f, 56.0f));
		break;
	}
	}
}

void SApexLanScreen::TickScreen(float Dt)
{
	ModalT = Approach(ModalT, Modal == EModal::None ? 0.0f : 1.0f, Dt, 14.0f);
	const EView V = CurrentView();
	if (V != LastView)
	{
		LastView = V;
		ViewT = 0.0f;
		FocusId = DefaultFocus();
	}
	ViewT += Dt;
	UApexNetSession* N = Net();
	if (!PendingAddress.IsEmpty() && N)
	{
		if (!N->IsActive() && !N->IsJoining())
		{
			for (const FApexNetRoomInfo& R : N->GetRooms())
			{
				if (R.Address.StartsWith(PendingAddress))
				{
					PendingAddress.Reset();
					if (R.Content != ApexNet::ContentVersion()) { ShowMessage(TEXT("对方的游戏版本不同，不能一起玩")); break; }
					N->JoinRoom(R);
					break;
				}
			}
		}
		if (!PendingAddress.IsEmpty() && FPlatformTime::Seconds() - PendingAddressT > 6.0)
		{
			PendingAddress.Reset();
			ShowMessage(TEXT("这个地址上没找到房间：确认房主已经创建房间、两边在同一个局域网，并且防火墙放行了游戏"));
		}
	}
}

void SApexLanScreen::OpenText(EText Kind)
{
	Click();
	TextKind = Kind;
	TextBuf = (Kind == EText::Name && PC.IsValid()) ? PC->GetNetPlayerName() : FString();
	Modal = EModal::Text;
	FocusId = IdTextOk;
}

void SApexLanScreen::CommitText()
{
	Click();
	Modal = EModal::None;
	if (TextKind == EText::Name)
	{
		if (PC.IsValid()) PC->SetNetPlayerName(TextBuf);
		return;
	}
	UApexNetSession* N = Net();
	FString Addr = TextBuf.TrimStartAndEnd();
	if (!N || Addr.IsEmpty()) return;
	if (!N->AddManualTarget(Addr))
	{
		ShowMessage(TEXT("地址格式不对：例如 192.168.1.23"));
		return;
	}
	FString Ip = Addr, Port;
	Addr.Split(TEXT(":"), &Ip, &Port);
	PendingAddress = Ip + TEXT(":");
	PendingAddressT = FPlatformTime::Seconds();
}

void SApexLanScreen::HostConfig(int32 MapStep, bool bToggleMode, int32 Weather)
{
	UApexNetSession* N = Net();
	if (!N || !N->IsHost()) return;
	const FApexNetRoom& R = N->GetRoom();
	bool bFree = R.Mode == TEXT("free");
	if (bToggleMode) bFree = !bFree;
	int32 M = MapIdx(R.Map);
	const int32 NM = FApexMapRegistry::NumMaps();
	if (MapStep != 0)
	{
		for (int32 k = 0; k < NM; ++k)
		{
			M = (M + MapStep + NM) % NM;
			if (bFree || !MapOf(M).bFreeRoam) break;
		}
	}
	if (!bFree && MapOf(M).bFreeRoam)
	{
		// 竞速只能在赛道上：游乐场切回第一条赛道
		M = 0;
	}
	N->HostSetConfig(MapOf(M).Id.ToString(), bFree ? TEXT("free") : TEXT("race"), Weather >= 0 ? Weather : R.Weather);
	Click();
}

void SApexLanScreen::OnActivate(int32 Id, const FVector2f& LocalPos, bool bMouse)
{
	UApexNetSession* N = Net();
	if (!PC.IsValid() || !N) return;
	if (Id >= IdRoom0 && Id < IdRoom0 + 8)
	{
		const int32 i = Id - IdRoom0;
		if (N->GetRooms().IsValidIndex(i))
		{
			Click();
			const FApexNetRoomInfo& R = N->GetRooms()[i];
			if (R.Content != ApexNet::ContentVersion()) { ShowMessage(TEXT("对方的游戏版本不同，不能一起玩（两边更新到同一版本）")); return; }
			if (R.Players >= R.Max) { ShowMessage(TEXT("房间已满（最多 8 人）")); return; }
			if (R.Phase != TEXT("lobby") && R.Phase != TEXT("free")) { ShowMessage(TEXT("房间正在比赛，等这一局结束再加入")); return; }
			N->JoinRoom(R);
		}
		return;
	}
	if (Id >= IdCMode0 && Id < IdCMode0 + 2)
	{
		Click();
		bCFree = (Id == IdCMode0 + 1);
		if (!bCFree && MapOf(CMap).bFreeRoam) CMap = 0;
		return;
	}
	if (Id >= IdCMap0 && Id < IdCMap0 + FApexMapRegistry::NumMaps())
	{
		Click();
		CMap = Id - IdCMap0;
		if (MapOf(CMap).bFreeRoam) bCFree = true;
		return;
	}
	if (Id >= IdCWeather0 && Id < IdCWeather0 + 3) { Click(); CWeather = Id - IdCWeather0; return; }
	if (Id >= IdWeather0 && Id < IdWeather0 + 3) { HostConfig(0, false, Id - IdWeather0); return; }
	switch (Id)
	{
	case IdCreate:
		Click();
		CMap = PC->GetCurrentMapIndex();
		bCFree = MapOf(CMap).bFreeRoam;
		CWeather = PC->GetCurrentWeatherIndex();
		Modal = EModal::Create;
		FocusId = IdCConfirm;
		break;
	case IdManual: OpenText(EText::Address); break;
	case IdName: OpenText(EText::Name); break;
	case IdBack: PC->CloseLan(); break;
	case IdCCancel: Click(); Modal = EModal::None; FocusId = IdCreate; break;
	case IdCConfirm:
		Click();
		Modal = EModal::None;
		if (Save.IsValid()) N->SetLocalProfile(PC->GetNetPlayerName(), FApexCarRegistry::Get(Save->VehicleIndex).Id.ToString(), Save->PaintPresetIndex);
		if (!N->HostRoom(FString(), MapOf(CMap).Id.ToString(), bCFree ? TEXT("free") : TEXT("race"), CWeather))
		{
			FString Why;
			N->TakeEndReason(Why);
			ShowMessage(Why.IsEmpty() ? FString(TEXT("创建房间失败")) : Why);
		}
		break;
	case IdMapPrev: HostConfig(-1, false, -1); break;
	case IdMapNext: HostConfig(1, false, -1); break;
	case IdModeToggle: HostConfig(0, true, -1); break;
	case IdCarPrev: if (Save.IsValid()) PC->SetVehicleCar(Save->VehicleIndex - 1); break;
	case IdCarNext: if (Save.IsValid()) PC->SetVehicleCar(Save->VehicleIndex + 1); break;
	case IdStartReady:
		Click();
		if (N->IsHost()) N->HostStart();
		else N->SetReady(!N->IsReady());
		break;
	case IdLeave: PC->NetLeave(); break;
	case IdReturnRoom: Click(); N->HostReturnToLobby(); break;
	case IdLeave2: PC->NetLeave(); break;
	case IdTextOk: CommitText(); break;
	case IdTextCancel: Click(); Modal = EModal::None; break;
	case IdJoinCancel: Click(); N->Leave(); N->StartBrowse(); break;
	case IdMsgOk: Click(); Modal = EModal::None; FocusId = DefaultFocus(); break;
	default: break;
	}
}

bool SApexLanScreen::OnBack()
{
	UApexNetSession* N = Net();
	if (Modal != EModal::None)
	{
		Click();
		Modal = EModal::None;
		FocusId = DefaultFocus();
		return true;
	}
	if (!PC.IsValid() || !N) return true;
	switch (CurrentView())
	{
	case EView::Joining: Click(); N->Leave(); N->StartBrowse(); break;
	case EView::Room: PC->NetLeave(); break;
	case EView::Browse: PC->CloseLan(); break;
	default: break;
	}
	return true;
}

bool SApexLanScreen::OnCaptureKey(const FKey& Key, bool bRepeat)
{
	if (Modal != EModal::Text) return false;
	if (Key == EKeys::BackSpace)
	{
		if (TextBuf.Len() > 0) TextBuf.LeftChopInline(1);
		return true;
	}
	if (Key == EKeys::Enter && !bRepeat) { CommitText(); return true; }
	if (Key == EKeys::Escape) { Click(); Modal = EModal::None; return true; }
	// 鼠标点按钮仍然可用；其余按键都当作打字，不移动焦点
	return !Key.IsMouseButton() && !Key.IsGamepadKey();
}

bool SApexLanScreen::OnTextChar(TCHAR C)
{
	if (Modal != EModal::Text) return false;
	if (C < 32 || C == 127) return true;
	if (TextKind == EText::Address)
	{
		if (!(FChar::IsDigit(C) || C == '.' || C == ':')) return true;
		if (TextBuf.Len() < 21) TextBuf.AppendChar(C);
	}
	else if (TextBuf.Len() < 16 && C != '"')
	{
		TextBuf.AppendChar(C);
	}
	return true;
}

bool SApexLanScreen::OnTrigger(int32 Dir)
{
	const EView V = CurrentView();
	if (Modal == EModal::None && (V == EView::Browse || V == EView::Room) && PC.IsValid() && Save.IsValid())
	{
		PC->SetVehicleCar(Save->VehicleIndex + Dir);
	}
	return true;
}

// =========================================================================
// 绘制
// =========================================================================

void SApexLanScreen::Button(FApexPainter& P, int32 Id, const FString& Zh, EApexIcon I, float FontPx) const
{
	const FApexItem* It = Find(Id);
	if (!It) return;
	const float Old = P.GetAlpha();
	if (!It->bEnabled) P.SetAlpha(Old * 0.35f);
	const float Sel = SelectOf(Id);
	if (Sel > 0.02f)
	{
		// 选中：主题色实心 + 深色字（灰底灰字看不清）
		const FApexRect& R = It->Rect;
		const FLinearColor Ac = Modal == EModal::Create ? MapAccent(CMap) : AccentColor();
		P.Skew(R, Mix(Paper(0.10f), Mix(Ac, Paper(), 0.12f + 0.2f * HoverOf(Id)), Sel));
		const FLinearColor C = Mix(TextHi(), Ink(), Sel);
		const float W = Measure(Zh, Font(EApexFont::Display, FontPx)).X;
		if (I != EApexIcon::None)
		{
			const float Total = FontPx + 12.0f + W;
			Icon(P, I, FVector2f(R.CX() - Total * 0.5f + FontPx * 0.5f, R.CY()), FontPx * 0.92f, C, 2.2f);
			P.Text(Zh, R.CX() - Total * 0.5f + FontPx + 12.0f, R.CY(), EApexFont::Display, FontPx, C);
		}
		else
		{
			P.Text(Zh, R.CX(), R.CY(), EApexFont::Display, FontPx, C, EApexH::Center);
		}
	}
	else
	{
		GhostButton(P, It->Rect, Zh, I, HoverOf(Id), PressOf(Id), FontPx);
	}
	if (IsFocused(Id)) FocusRing(P, It->Rect);
	P.SetAlpha(Old);
}

void SApexLanScreen::PaintScreen(FApexPainter& P, const FVector2f& S) const
{
	const float Base = P.GetAlpha();
	P.SetAlpha(Base * EaseOut(OpenT / 0.3f));
	switch (CurrentView())
	{
	case EView::Browse:
	case EView::Joining: PaintBrowse(P, S); break;
	case EView::Room: PaintRoom(P, S); break;
	case EView::InGame: PaintInGame(P, S); break;
	}
	if (CurrentView() == EView::Joining) PaintJoining(P, S);
	P.SetAlpha(Base);
	if (Modal == EModal::Create) PaintCreate(P, S);
	else if (Modal == EModal::Text) PaintText(P, S);
	else if (Modal == EModal::Message) PaintMessage(P, S);
}

void SApexLanScreen::PaintBrowse(FApexPainter& P, const FVector2f& S) const
{
	const UApexNetSession* N = Net();
	const FLinearColor Accent = AccentColor();
	P.RectH(FApexRect(-2, -2, S.X + 4, S.Y + 4), InkDeep(0.86f), InkDeep(0.50f));
	const float X = X0(S);
	ScreenTitle(P, X, 96.0f, TEXT("局域网联机"), TEXT("LAN PLAY"), Accent, 56.0f);
	P.Text(TEXT("同一个 Wi-Fi / 路由器下的房间会自动出现，电脑、Mac、iPhone 可以同房间"), X + 30.0f, 156.0f, EApexFont::Body, 19.0f, TextMid());

	const TArray<FApexNetRoomInfo>& Rooms = N ? N->GetRooms() : TArray<FApexNetRoomInfo>();
	if (Rooms.Num() == 0)
	{
		const FApexRect R = RoomRow(S, 0);
		const FApexRect Box(R.X, R.Y, R.W, 300.0f);
		P.Skew(Box, Paper(0.05f));
		P.StrokeSkew(Box, 1.5f, Paper(0.14f));
		const int32 Dots = 1 + int32(TimeNow * 2.0f) % 3;
		P.Text(FString(TEXT("正在搜索房间")) + FString::ChrN(Dots, '.'), Box.X + 44.0f, Box.Y + 64.0f, EApexFont::Display, 32.0f, TextHi());
		P.Text(TEXT("没有房间就自己点“创建房间”，让朋友在他那边加入"), Box.X + 44.0f, Box.Y + 124.0f, EApexFont::Body, 19.0f, TextMid());
		P.Text(TEXT("Windows 第一次会弹防火墙提示：勾选“专用网络”并允许"), Box.X + 44.0f, Box.Y + 164.0f, EApexFont::Body, 19.0f, TextMid());
		P.Text(TEXT("iPhone 第一次会问“查找本地网络上的设备”：选允许"), Box.X + 44.0f, Box.Y + 204.0f, EApexFont::Body, 19.0f, TextMid());
		P.Text(TEXT("找不到？用右边“输入 IP 加入”，房主的房间界面上有地址"), Box.X + 44.0f, Box.Y + 244.0f, EApexFont::Body, 19.0f, TextMid());
	}
	for (int32 i = 0; i < FMath::Min(Rooms.Num(), 7); ++i)
	{
		const FApexNetRoomInfo& Rm = Rooms[i];
		const FApexRect R = RectOf(IdRoom0 + i);
		const float H = HoverOf(IdRoom0 + i);
		const int32 Mi = MapIdx(Rm.Map);
		P.Skew(R, Mix(Paper(0.07f), Paper(0.16f), H));
		P.Skew(FApexRect(R.X, R.Y, 7.0f, R.H), MapAccent(Mi));
		if (const FSlateBrush* B = ThumbBrush(Mi))
		{
			P.Image(FApexRect(R.X + 22.0f, R.Y + 8.0f, 100.0f, R.H - 16.0f), B, FLinearColor(1, 1, 1, 0.95f));
		}
		P.TextFit(Rm.Name, R.X + 142.0f, R.Y + 24.0f, EApexFont::Display, 26.0f, R.W - 420.0f, TextHi());
		P.TextFit(FString::Printf(TEXT("%s · %s · %s · %s"), *Rm.HostName, *PlatName(Rm.Plat), *MapName(Rm.Map), *ModeName(Rm.Mode)), R.X + 142.0f, R.Y + 52.0f, EApexFont::Body, 17.0f, R.W - 420.0f, TextMid());
		const bool bLobby = Rm.Phase == TEXT("lobby"), bFree = Rm.Phase == TEXT("free");
		const bool bBadVer = Rm.Content != ApexNet::ContentVersion();
		const FString Badge = bBadVer ? FString(TEXT("版本不同")) : (bLobby ? FString(TEXT("等待中")) : (bFree ? FString(TEXT("自由驾驶中")) : FString(TEXT("比赛中"))));
		P.Text(Badge, R.R() - 150.0f, R.CY(), EApexFont::BodyBold, 18.0f, bBadVer ? Red() : ((bLobby || bFree) ? Green() : Orange()), EApexH::Right);
		P.Text(FString::Printf(TEXT("%d/%d"), Rm.Players, Rm.Max), R.R() - 40.0f, R.CY(), EApexFont::NumHeavy, 36.0f, TextHi(), EApexH::Right);
		if (IsFocused(IdRoom0 + i)) FocusRing(P, R);
	}

	// 右侧
	{
		const FApexRect R = RectOf(IdCreate);
		PrimaryButton(P, R, TEXT("创建房间"), TEXT("当房主：选地图和模式"), Accent, HoverOf(IdCreate), PressOf(IdCreate), TimeNow, 34.0f);
		if (IsFocused(IdCreate)) FocusRing(P, R, Slant, 8.0f);
	}
	Button(P, IdManual, TEXT("输入 IP 加入"), EApexIcon::Map);
	Button(P, IdName, FString::Printf(TEXT("车手名：%s"), PC.IsValid() ? *PC->GetNetPlayerName() : TEXT("")), EApexIcon::Pad);
	Button(P, IdBack, TEXT("返回主菜单"), EApexIcon::Home);
	const FApexRect B3 = SideButton(S, 3);
	const FString CarZh = Save.IsValid() ? FApexCarRegistry::Get(Save->VehicleIndex).Name : FString();
	P.Text(FString::Printf(TEXT("车辆：%s（Z / C 换车）"), *CarZh), B3.X + 6.0f, B3.B() + 44.0f, EApexFont::BodyBold, 19.0f, TextHi());
	P.Text(FString::Printf(TEXT("本机地址：%s"), N ? *N->GetLocalAddressText() : TEXT("")), B3.X + 6.0f, B3.B() + 80.0f, EApexFont::Body, 18.0f, TextMid());
}

void SApexLanScreen::PaintPlayers(FApexPainter& P, const FApexRect& Area, bool bResults) const
{
	const UApexNetSession* N = Net();
	if (!N) return;
	const FApexNetRoom& R = N->GetRoom();
	TArray<const FApexNetPlayer*> List;
	for (const FApexNetPlayer& Pl : R.Players) List.Add(&Pl);
	if (bResults)
	{
		List.Sort([](const FApexNetPlayer& A, const FApexNetPlayer& B) { return (A.Rank > 0 ? A.Rank : 99) < (B.Rank > 0 ? B.Rank : 99); });
	}
	const float RowH = bResults ? 64.0f : 70.0f;
	for (int32 i = 0; i < ApexNet::MaxPlayers; ++i)
	{
		const FApexRect Row(Area.X, Area.Y + i * (RowH + 8.0f), Area.W, RowH);
		if (!List.IsValidIndex(i))
		{
			if (!bResults)
			{
				P.Skew(Row, Paper(0.025f));
				P.Text(TEXT("空位"), Row.X + 40.0f, Row.CY(), EApexFont::Body, 18.0f, TextLow());
			}
			continue;
		}
		const FApexNetPlayer& Pl = *List[i];
		const bool bMe = Pl.Slot == N->GetLocalSlot();
		P.Skew(Row, bMe ? WithA(AccentColor(), 0.26f) : Paper(0.07f));
		float X = Row.X + 24.0f;
		if (bResults)
		{
			P.Text(Pl.Rank > 0 ? FString::FromInt(Pl.Rank) : FString(TEXT("—")), X + 18.0f, Row.CY(), EApexFont::NumHeavy, 38.0f, Pl.Rank == 1 ? Gold() : TextHi(), EApexH::Center);
			X += 70.0f;
		}
		const float NameW = P.Text(Pl.Name, X, Row.CY() - 11.0f, EApexFont::Display, 25.0f, TextHi());
		FString Badge2 = PlatName(Pl.Plat);
		if (Pl.Slot == 0) Badge2 += TEXT(" · 房主");
		if (bMe) Badge2 += TEXT(" · 你");
		P.Text(Badge2, X + NameW + 14.0f, Row.CY() - 11.0f, EApexFont::BodyBold, 15.0f, bMe ? TextHi() : TextMid());
		P.Text(CarName(Pl.Car), X, Row.CY() + 17.0f, EApexFont::Body, 16.0f, TextMid());
		if (bResults)
		{
			const FString Time = Pl.FinishMs >= 0 ? Ms(Pl.FinishMs) : (R.Phase == EApexNetPhase::Results ? FString(TEXT("未完成")) : FString(TEXT("比赛中")));
			P.Text(Time, Row.R() - 360.0f, Row.CY(), EApexFont::NumHeavy, 30.0f, Pl.FinishMs >= 0 ? TextHi() : TextMid(), EApexH::Right);
			P.Text(FString::Printf(TEXT("最快圈 %s"), *Ms(Pl.BestMs)), Row.R() - 200.0f, Row.CY() - 11.0f, EApexFont::Body, 16.0f, TextMid(), EApexH::Right);
			P.Text(FString::Printf(TEXT("漂移 %d"), Pl.Drift), Row.R() - 200.0f, Row.CY() + 15.0f, EApexFont::Body, 16.0f, TextMid(), EApexH::Right);
			if (R.Phase != EApexNetPhase::Results && Pl.FinishMs < 0) P.Text(TEXT("…"), Row.R() - 40.0f, Row.CY(), EApexFont::NumHeavy, 30.0f, TextMid(), EApexH::Right);
		}
		else
		{
			const FString St = Pl.Slot == 0 ? FString(TEXT("房主")) : (Pl.bReady ? FString(TEXT("已准备")) : FString(TEXT("未准备")));
			P.Text(St, Row.R() - 140.0f, Row.CY(), EApexFont::BodyBold, 19.0f, (Pl.Slot == 0 || Pl.bReady) ? Green() : TextMid(), EApexH::Right);
			if (Pl.Slot != 0) P.Text(FString::Printf(TEXT("%dms"), Pl.PingMs), Row.R() - 30.0f, Row.CY(), EApexFont::Num, 20.0f, TextMid(), EApexH::Right);
		}
	}
}

void SApexLanScreen::PaintRoom(FApexPainter& P, const FVector2f& S) const
{
	const UApexNetSession* N = Net();
	if (!N) return;
	const FApexNetRoom& R = N->GetRoom();
	const bool bHost = N->IsHost();
	const FLinearColor Accent = AccentColor();
	P.RectH(FApexRect(-2, -2, S.X + 4, S.Y + 4), InkDeep(0.86f), InkDeep(0.50f));
	const float X = X0(S);
	ScreenTitle(P, X, 96.0f, R.Name, TEXT("ROOM"), Accent, 52.0f);
	const FString Sub = bHost
		? FString::Printf(TEXT("你是房主 · 别人找不到房间时，让对方输入：%s"), *N->GetLocalAddressText())
		: FString::Printf(TEXT("已加入 · 延迟 %dms · 等房主开始"), N->GetRttMs());
	P.Text(Sub, X + 30.0f, 156.0f, EApexFont::Body, 19.0f, TextMid());
	const FApexRect L0 = RoomRow(S, 0);
	PaintPlayers(P, FApexRect(L0.X, L0.Y, L0.W, 0.0f), false);

	const FApexRect B0 = SideButton(S, 0);
	const float RX = B0.X, RW = B0.W;
	const int32 Mi = MapIdx(R.Map);
	if (const FSlateBrush* Br = ThumbBrush(Mi))
	{
		P.Image(FApexRect(RX, 196.0f, RW, 176.0f), Br, FLinearColor::White);
	}
	P.RectV(FApexRect(RX, 290.0f, RW, 82.0f), Ink(0.0f), Ink(0.85f));
	P.Text(MapOf(Mi).NameZh, RX + 18.0f, 344.0f, EApexFont::Display, 30.0f, TextHi());
	P.Text(MapOf(Mi).NameEn, RX + RW - 16.0f, 348.0f, EApexFont::Num, 18.0f, Fade(Accent, 0.95f), EApexH::Right);
	const FString WeatherZh = MapOf(Mi).Weathers.IsValidIndex(R.Weather) ? MapOf(Mi).Weathers[R.Weather].Name : FString();
	if (bHost)
	{
		Button(P, IdMapPrev, FString(), EApexIcon::ArrowLeft, 26.0f);
		Button(P, IdMapNext, FString(), EApexIcon::ArrowRight, 26.0f);
		P.Text(TEXT("换地图"), RX + RW * 0.5f, 412.0f, EApexFont::BodyBold, 19.0f, TextMid(), EApexH::Center);
		Button(P, IdModeToggle, FString::Printf(TEXT("模式：%s（点击切换）"), *ModeName(R.Mode)), EApexIcon::None, 20.0f);
		for (int32 i = 0; i < 3; ++i)
		{
			const FString Wn = MapOf(Mi).Weathers.IsValidIndex(i) ? MapOf(Mi).Weathers[i].Name : FString::FromInt(i + 1);
			Button(P, IdWeather0 + i, Wn, EApexIcon::None, 17.0f);
		}
	}
	else
	{
		P.Text(FString::Printf(TEXT("模式：%s"), *ModeName(R.Mode)), RX + 6.0f, 420.0f, EApexFont::BodyBold, 22.0f, TextHi());
		P.Text(FString::Printf(TEXT("天气：%s"), *WeatherZh), RX + 6.0f, 470.0f, EApexFont::BodyBold, 22.0f, TextHi());
		P.Text(TEXT("地图和模式由房主选"), RX + 6.0f, 520.0f, EApexFont::Body, 18.0f, TextMid());
	}
	Button(P, IdCarPrev, FString(), EApexIcon::ArrowLeft, 26.0f);
	Button(P, IdCarNext, FString(), EApexIcon::ArrowRight, 26.0f);
	const FString CarZh = Save.IsValid() ? FApexCarRegistry::Get(Save->VehicleIndex).Name : FString();
	P.Text(CarZh, RX + RW * 0.5f, 628.0f, EApexFont::Display, 26.0f, TextHi(), EApexH::Center);
	P.Text(TEXT("我的车"), RX + RW * 0.5f, 656.0f, EApexFont::Body, 15.0f, TextMid(), EApexH::Center);
	{
		const FApexRect SR = RectOf(IdStartReady);
		const FString Zh = bHost ? (R.Mode == TEXT("free") ? FString(TEXT("开始自由驾驶")) : FString(TEXT("开始比赛"))) : (N->IsReady() ? FString(TEXT("取消准备")) : FString(TEXT("准备")));
		const FString SubT = bHost ? FString::Printf(TEXT("%d 人 · %s"), R.Players.Num(), *MapOf(Mi).NameZh) : FString(TEXT("准备好了告诉房主"));
		PrimaryButton(P, SR, Zh, SubT, Accent, HoverOf(IdStartReady), PressOf(IdStartReady), TimeNow, 32.0f);
		if (IsFocused(IdStartReady)) FocusRing(P, SR, Slant, 8.0f);
	}
	Button(P, IdLeave, bHost ? TEXT("关闭房间") : TEXT("离开房间"), EApexIcon::Exit);
}

void SApexLanScreen::PaintInGame(FApexPainter& P, const FVector2f& S) const
{
	const UApexNetSession* N = Net();
	if (!N) return;
	const FApexNetRoom& R = N->GetRoom();
	const FLinearColor Accent = AccentColor();
	const float CX = S.X * 0.5f;
	const FApexRect Panel(CX - 600.0f, 150.0f, 1200.0f, 800.0f);
	if (R.Phase == EApexNetPhase::Loading)
	{
		// 等其他人加载：车已在发车位，半透明的小面板，不挡太多画面
		const FApexRect Box(CX - 520.0f, S.Y - 300.0f, 1040.0f, 210.0f);
		P.Skew(Box, InkDeep(0.78f));
		int32 Ready = 0;
		for (const FApexNetPlayer& Pl : R.Players) if (Pl.Loaded == R.Map) ++Ready;
		P.Text(TEXT("等待其他玩家加载地图"), Box.X + 50.0f, Box.Y + 58.0f, EApexFont::Display, 34.0f, TextHi());
		P.Text(FString::Printf(TEXT("%d / %d 已就位 · %s · %s"), Ready, R.Players.Num(), *MapName(R.Map), *ModeName(R.Mode)), Box.X + 50.0f, Box.Y + 104.0f, EApexFont::BodyBold, 20.0f, TextMid());
		Button(P, IdLeave2, TEXT("离开房间"), EApexIcon::Exit);
		return;
	}
	Backdrop(P, S, 10.0f, 0.55f);
	P.Skew(Panel, InkDeep(0.72f));
	const bool bResults = R.Phase == EApexNetPhase::Results;
	FString Title = bResults ? FString(TEXT("比赛结果")) : FString(TEXT("完成！等其他车手冲线"));
	ScreenTitle(P, Panel.X + 30.0f, Panel.Y + 64.0f, Title, bResults ? TEXT("RESULTS") : TEXT("FINISHED"), Accent, 46.0f);
	if (!bResults && N->GetEndTime() > 0.0)
	{
		const int32 Left = FMath::Max(0, FMath::CeilToInt(N->GetEndTime() - UApexNetSession::Now()));
		P.Text(FString::Printf(TEXT("%d 秒后结算"), Left), Panel.R() - 40.0f, Panel.Y + 64.0f, EApexFont::BodyBold, 22.0f, TextMid(), EApexH::Right);
	}
	else if (bResults && !N->IsHost())
	{
		P.Text(TEXT("等房主返回房间"), Panel.R() - 40.0f, Panel.Y + 64.0f, EApexFont::BodyBold, 22.0f, TextMid(), EApexH::Right);
	}
	PaintPlayers(P, FApexRect(Panel.X + 40.0f, Panel.Y + 130.0f, Panel.W - 80.0f, 0.0f), true);
	if (N->IsHost() && bResults)
	{
		const FApexRect RR = RectOf(IdReturnRoom);
		PrimaryButton(P, RR, TEXT("返回房间"), TEXT("再来一局"), Accent, HoverOf(IdReturnRoom), PressOf(IdReturnRoom), TimeNow, 28.0f);
		if (IsFocused(IdReturnRoom)) FocusRing(P, RR, Slant, 8.0f);
	}
	Button(P, IdLeave2, TEXT("离开房间"), EApexIcon::Exit);
}

void SApexLanScreen::PaintJoining(FApexPainter& P, const FVector2f& S) const
{
	Backdrop(P, S, 10.0f, 0.6f);
	const int32 Dots = 1 + int32(TimeNow * 2.0f) % 3;
	P.Text(FString(TEXT("正在加入房间")) + FString::ChrN(Dots, '.'), S.X * 0.5f, S.Y * 0.5f - 30.0f, EApexFont::Display, 40.0f, TextHi(), EApexH::Center);
	Button(P, IdJoinCancel, TEXT("取消"), EApexIcon::None, 22.0f);
}

void SApexLanScreen::PaintCreate(FApexPainter& P, const FVector2f& S) const
{
	const float A = EaseOut(ModalT);
	const float Old = P.GetAlpha();
	P.SetAlpha(Old * A);
	Backdrop(P, S, 12.0f, 0.7f);
	const float CX = S.X * 0.5f, PX = CX - 620.0f, PY = S.Y * 0.5f - 330.0f;
	const FApexRect Panel(PX, PY, 1240.0f, 660.0f);
	P.Skew(Panel, InkDeep(0.92f));
	const FLinearColor Accent = MapAccent(CMap);
	ScreenTitle(P, PX + 30.0f, PY + 66.0f, TEXT("创建房间"), TEXT("NEW ROOM"), Accent, 44.0f);
	P.Text(TEXT("模式"), PX + 62.0f, PY + 122.0f, EApexFont::BodyBold, 18.0f, TextMid());
	Button(P, IdCMode0, TEXT("竞速 3 圈"), EApexIcon::ModeCircuit, 22.0f);
	Button(P, IdCMode0 + 1, TEXT("自由驾驶"), EApexIcon::ModeFree, 22.0f);
	P.Text(TEXT("地图（游乐场只能自由驾驶）"), PX + 62.0f, PY + 232.0f, EApexFont::BodyBold, 18.0f, TextMid());
	for (int32 i = 0; i < FApexMapRegistry::NumMaps(); ++i)
	{
		const FApexItem* It = Find(IdCMap0 + i);
		if (!It) continue;
		const FApexRect& R = It->Rect;
		const float Fa = It->bEnabled ? 1.0f : 0.35f;
		const float Oa = P.GetAlpha();
		P.SetAlpha(Oa * Fa);
		if (const FSlateBrush* B = ThumbBrush(i)) P.Image(R, B, FLinearColor::White);
		P.RectV(FApexRect(R.X, R.B() - 64.0f, R.W, 64.0f), Ink(0.0f), Ink(0.9f));
		P.TextFit(MapOf(i).NameZh, R.X + 14.0f, R.B() - 24.0f, EApexFont::Display, 22.0f, R.W - 28.0f, TextHi());
		if (CMap == i) P.StrokeRect(R.Inset(-3.0f), 4.0f, MapAccent(i));
		if (IsFocused(IdCMap0 + i)) FocusRing(P, R, 0.0f);
		P.SetAlpha(Oa);
	}
	P.Text(TEXT("天气"), PX + 62.0f, PY + 448.0f, EApexFont::BodyBold, 18.0f, TextMid());
	for (int32 i = 0; i < 3; ++i)
	{
		const FString Wn = MapOf(CMap).Weathers.IsValidIndex(i) ? MapOf(CMap).Weathers[i].Name : FString::FromInt(i + 1);
		Button(P, IdCWeather0 + i, Wn, EApexIcon::None, 19.0f);
	}
	Button(P, IdCCancel, TEXT("取消"), EApexIcon::None, 22.0f);
	{
		const FApexRect R = RectOf(IdCConfirm);
		PrimaryButton(P, R, TEXT("创建"), FString(), Accent, HoverOf(IdCConfirm), PressOf(IdCConfirm), TimeNow, 28.0f);
		if (IsFocused(IdCConfirm)) FocusRing(P, R, Slant, 8.0f);
	}
	P.SetAlpha(Old);
}

void SApexLanScreen::PaintText(FApexPainter& P, const FVector2f& S) const
{
	Backdrop(P, S, 12.0f, 0.75f);
	const float CX = S.X * 0.5f, CY = S.Y * 0.5f;
	const FApexRect Panel(CX - 420.0f, CY - 190.0f, 840.0f, 370.0f);
	P.Skew(Panel, InkDeep(0.92f));
	const bool bName = TextKind == EText::Name;
	P.Text(bName ? TEXT("修改车手名") : TEXT("输入房主地址"), Panel.X + 50.0f, Panel.Y + 60.0f, EApexFont::Display, 36.0f, TextHi());
	const FApexRect Box(Panel.X + 50.0f, Panel.Y + 104.0f, Panel.W - 100.0f, 70.0f);
	P.Rect(Box, Paper(0.10f));
	P.StrokeRect(Box, 2.0f, AccentColor());
	const float W = P.Text(TextBuf, Box.X + 20.0f, Box.CY(), EApexFont::Display, 32.0f, TextHi());
	if (FMath::Frac(TimeNow * 1.6f) < 0.6f) P.Rect(FApexRect(Box.X + 24.0f + W, Box.Y + 16.0f, 3.0f, Box.H - 32.0f), TextHi());
	P.Text(bName ? TEXT("最多 16 个字，其他人在房间和赛道上看到的就是这个名字") : TEXT("例如 192.168.1.23（房主的房间界面上有显示），回车确认"),
		Box.X, Box.B() + 30.0f, EApexFont::Body, 17.0f, TextMid());
	Button(P, IdTextCancel, TEXT("取消"), EApexIcon::None, 22.0f);
	Button(P, IdTextOk, bName ? TEXT("确定") : TEXT("连接"), EApexIcon::Check, 22.0f);
}

void SApexLanScreen::PaintMessage(FApexPainter& P, const FVector2f& S) const
{
	Backdrop(P, S, 12.0f, 0.75f);
	const float CX = S.X * 0.5f, CY = S.Y * 0.5f;
	const FApexRect Panel(CX - 460.0f, CY - 150.0f, 920.0f, 320.0f);
	P.Skew(Panel, InkDeep(0.92f));
	P.Text(TEXT("提示"), Panel.X + 50.0f, Panel.Y + 56.0f, EApexFont::Display, 32.0f, AccentColor());
	P.TextWrap(Message, Panel.X + 50.0f, Panel.Y + 100.0f, Panel.W - 100.0f, EApexFont::Body, 22.0f, 34.0f, TextHi(), 4);
	Button(P, IdMsgOk, TEXT("知道了"), EApexIcon::Check, 22.0f);
}
