#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Containers/Ticker.h"
#include "Net/ApexNetTypes.h"
#include "ApexNetSession.generated.h"

class FSocket;
class FInternetAddr;
class FJsonObject;

/**
 * 局域网联机会话（跨关卡存在）：找房间、开房、加入、房间状态机、车辆状态收发和傀儡插值。
 * 只管网络和规则，不碰游戏对象；PlayerController 每帧读它的状态驱动比赛和傀儡车。
 */
UCLASS()
class APEXDRIFT_API UApexNetSession : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	static UApexNetSession* Get(const UObject* WorldContext);
	static double Now();

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// ---- 找房间
	void StartBrowse();
	void StopBrowse();
	bool IsBrowsing() const { return bBrowsing; }
	const TArray<FApexNetRoomInfo>& GetRooms() const { return Rooms; }
	/** 手动输入的地址（ip 或 ip:port）：加进探测目标，找到就出现在列表里；返回地址是否合法 */
	bool AddManualTarget(const FString& Address);

	// ---- 开房 / 加入 / 离开
	bool HostRoom(const FString& RoomName, const FString& MapId, const FString& Mode, int32 Weather);
	void JoinRoom(const FApexNetRoomInfo& Room);
	void Leave();

	// ---- 房主操作
	void HostSetConfig(const FString& MapId, const FString& Mode, int32 Weather);
	bool HostStart();
	void HostReturnToLobby();

	// ---- 本地玩家
	void SetLocalProfile(const FString& Name, const FString& Car, int32 Paint);
	void SetReady(bool bReady);
	bool IsReady() const { return Local.bReady; }
	void SetLoaded(const FString& MapId);
	void SetFinish(int32 FinishMs, int32 BestMs, int32 Drift);
	void ClearRaceResult();
	/** 每帧调用，内部按 30Hz 发送 */
	void SubmitLocalCar(const FApexNetCarState& State);

	// ---- 状态
	EApexNetRole GetRole() const { return Role; }
	bool IsActive() const { return Role != EApexNetRole::None && (Role == EApexNetRole::Host || LocalSlot >= 0); }
	bool IsHost() const { return Role == EApexNetRole::Host; }
	bool IsJoining() const { return Role == EApexNetRole::Client && LocalSlot < 0; }
	int32 GetLocalSlot() const { return LocalSlot; }
	const FApexNetRoom& GetRoom() const { return Room; }
	int32 GetRaceId() const { return RaceId; }
	/** 本地时钟上 GO 的时刻（倒计时 / 比赛中有效，否则 0） */
	double GetGoTime() const { return GoTime; }
	/** 本地时钟上强制结算的时刻，没有为 0 */
	double GetEndTime() const { return EndTime; }
	int32 GetRttMs() const { return FMath::RoundToInt(RttMs); }
	int32 GetBoundPort() const { return BoundPort; }
	FString GetLocalAddressText() const;
	/** 会话结束（房主关房 / 掉线 / 被踢 / 加入失败）时返回一次原因 */
	bool TakeEndReason(FString& Out);

	// ---- 远端车
	bool SampleRemote(int32 Slot, double AtTime, FApexNetSample& Out) const;
	/** 每秒统计：收到的远端车辆记录数 */
	int32 GetRecvRate() const { return RecvRate; }

	// ---- 测试日志（-ApexNetLog）
	bool bLog = false;
	/** 傀儡车画在“现在 − 这么多秒”（0 = 外推到当前；-ApexNetDelay= 可调） */
	double RenderDelay = 0.0;
	void LogLine(const FString& S);

private:
	bool Tick(float Dt);
	bool OpenSocket(bool bHostPort);
	void CloseSocket();
	void EndSession(const FString& Reason);

	void SendRaw(const FInternetAddr& To, uint8 Type, const uint8* Payload, int32 Len);
	void SendJson(const FInternetAddr& To, uint8 Type, const TSharedRef<FJsonObject>& Obj);
	void Receive();
	void HandlePacket(const uint8* Data, int32 Len, const TSharedRef<FInternetAddr>& From);

	// 找房间
	void TickBrowse(double T);
	void BuildDiscoverTargets();
	void OnRoomInfo(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From);

	// 房主
	void HostTick(double T);
	void HostOnDiscover(const TSharedRef<FInternetAddr>& From);
	void HostOnJoin(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From);
	void HostOnPlayer(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From);
	void HostOnCar(const uint8* Data, int32 Len, const TSharedRef<FInternetAddr>& From);
	void HostOnLeave(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From);
	FApexNetPlayer* HostFindByAddr(const FInternetAddr& A);
	void HostSetPhase(EApexNetPhase P);
	void HostComputeRanks();
	void HostBroadcastState();
	void HostSendCars();
	void HostKick(int32 Slot, const FString& Reason);
	TSharedRef<FJsonObject> RoomStateJson(double T) const;
	TSharedRef<FJsonObject> RoomSummaryJson() const;
	void Touch() { ++Room.Rev; bStateDirty = true; }

	// 客户端
	void ClientTick(double T);
	void ClientOnJoinResult(const TSharedPtr<FJsonObject>& J);
	void ClientOnRoomState(const TSharedPtr<FJsonObject>& J);
	void ClientOnCars(const uint8* Data, int32 Len);
	void ClientSendPlayer();
	TSharedRef<FJsonObject> PlayerJson() const;

	// 远端车
	struct FTrack
	{
		TArray<TPair<double, FApexNetCarState>> Snaps;   // 本地时刻（已对齐时钟）
		double OffMin = 1e18, OffPrev = 1e18, OffWinStart = 0.0;
		uint16 LastSeq = 0;
		bool bHas = false;
		double Teleport = -1.0;
	};
	void AddRemote(const FApexNetCarState& S, double RecvT);
	TMap<int32, FTrack> Tracks;

	FTSTicker::FDelegateHandle TickHandle;
	FSocket* Socket = nullptr;
	int32 BoundPort = 0;
	EApexNetRole Role = EApexNetRole::None;
	int32 LocalSlot = -1;
	uint32 Token = 0;
	FApexNetPlayer Local;
	FApexNetRoom Room;
	bool bStateDirty = false;
	double LastStateSend = 0.0;
	double LastCarsSend = 0.0;
	double PhaseStart = 0.0;
	double GoTime = 0.0;
	double EndTime = 0.0;
	double FirstFinishTime = 0.0;
	FString PendingEndReason;
	int32 RaceId = 0;          // 每次开始加一：旧包里的加载 / 成绩不算进新一局
	bool bSeenSelf = false;    // 客户端：在房间状态里见过自己（之后不见了 = 被移出）

	// 客户端
	TSharedPtr<FInternetAddr> HostAddr;
	double JoinStart = 0.0, LastJoinSend = 0.0, LastHostHeard = 0.0, LastPlayerSend = 0.0, LastPingSend = 0.0;
	double RttMs = 0.0;
	bool bPlayerDirty = false;
	bool bGoKnown = false;

	// 本地车
	FApexNetCarState LocalCar;
	bool bLocalCarValid = false;
	double LastCarSend = 0.0;
	uint16 CarSeq = 0;

	// 找房间
	bool bBrowsing = false;
	TArray<FApexNetRoomInfo> Rooms;
	TArray<TSharedRef<FInternetAddr>> BroadcastTargets;
	TArray<TSharedRef<FInternetAddr>> SweepTargets;
	TArray<TSharedRef<FInternetAddr>> ManualTargets;
	int32 SweepCursor = 0;
	double LastBroadcast = 0.0, LastTargetsBuild = -100.0;

	// 统计
	int32 RecvCount = 0, RecvRate = 0;
	double RecvRateT = 0.0;
	TArray<FString> LogLines;
	double LogFlushT = 0.0;
	void FlushLog();
};
