#pragma once

#include "CoreMinimal.h"
#include "UI/ApexScreen.h"

class UApexNetSession;

/**
 * 局域网联机界面：找房间列表 → 创建房间 / 加入 → 房间（玩家、地图、开始 / 准备）→ 比赛中的等待和结算。
 * 显示哪一页由联机会话的状态决定，弹窗（创建、改名、手动 IP、提示）是本地状态。
 */
class SApexLanScreen : public SApexScreen
{
public:
	enum EId : int32
	{
		IdRoom0 = 100,
		IdCreate = 200, IdManual = 201, IdName = 202, IdBack = 203,
		IdCMode0 = 300, IdCMap0 = 310, IdCWeather0 = 320, IdCConfirm = 330, IdCCancel = 331,
		IdMapPrev = 400, IdMapNext = 401, IdModeToggle = 402, IdWeather0 = 410, IdCarPrev = 420, IdCarNext = 421,
		IdStartReady = 430, IdLeave = 431,
		IdReturnRoom = 500, IdLeave2 = 501,
		IdTextOk = 600, IdTextCancel = 601,
		IdJoinCancel = 700,
		IdMsgOk = 800,
	};

	void ShowMessage(const FString& Text);

protected:
	virtual void BuildItems(const FVector2f& S) override;
	virtual void PaintScreen(FApexPainter& P, const FVector2f& S) const override;
	virtual void TickScreen(float Dt) override;
	virtual void OnShown() override;
	virtual void OnActivate(int32 Id, const FVector2f& LocalPos, bool bMouse) override;
	virtual bool OnBack() override;
	virtual bool OnCaptureKey(const FKey& Key, bool bRepeat) override;
	virtual bool OnTextChar(TCHAR C) override;
	virtual bool OnTrigger(int32 Dir) override;
	virtual int32 DefaultFocus() const override;
	virtual bool BlocksMouse(const FVector2f& P) const override;

private:
	enum class EView : uint8 { Browse, Joining, Room, InGame };
	enum class EModal : uint8 { None, Create, Text, Message };
	enum class EText : uint8 { Name, Address };

	UApexNetSession* Net() const;
	EView CurrentView() const;
	FLinearColor AccentColor() const;
	float X0(const FVector2f& S) const { return FMath::Max(80.0f, (S.X - 1760.0f) * 0.5f); }

	void PaintBrowse(FApexPainter& P, const FVector2f& S) const;
	void PaintRoom(FApexPainter& P, const FVector2f& S) const;
	void PaintInGame(FApexPainter& P, const FVector2f& S) const;
	void PaintPlayers(FApexPainter& P, const FApexRect& R, bool bResults) const;
	void PaintCreate(FApexPainter& P, const FVector2f& S) const;
	void PaintText(FApexPainter& P, const FVector2f& S) const;
	void PaintMessage(FApexPainter& P, const FVector2f& S) const;
	void PaintJoining(FApexPainter& P, const FVector2f& S) const;
	void Button(FApexPainter& P, int32 Id, const FString& Zh, EApexIcon I, float FontPx = 22.0f) const;

	FApexRect RoomRow(const FVector2f& S, int32 i) const;
	FApexRect SideButton(const FVector2f& S, int32 i) const;
	void OpenText(EText Kind);
	void CommitText();
	void HostConfig(int32 MapStep, bool bToggleMode, int32 Weather);

	EModal Modal = EModal::None;
	float ModalT = 0.0f;
	// 创建房间
	int32 CMap = 0;
	bool bCFree = false;
	int32 CWeather = 0;
	// 文本输入
	EText TextKind = EText::Name;
	FString TextBuf;
	FString Message;
	// 手动 IP：找到这个地址的房间就自动加入
	FString PendingAddress;
	double PendingAddressT = 0.0;
	EView LastView = EView::Browse;
	float ViewT = 0.0f;
};
