#pragma once

#include "CoreMinimal.h"

class FInternetAddr;

/** 局域网联机协议常量与数据结构，协议说明见 Tools/net/LAN_PROTOCOL.md（UE 与移动版共用） */
namespace ApexNet
{
	constexpr uint8 Proto = 1;
	constexpr int32 BasePort = 47820;
	constexpr int32 NumPorts = 8;
	constexpr int32 MaxPlayers = 8;
	constexpr int32 HeaderSize = 8;
	constexpr int32 CarRecordSize = 60;
	/** 游戏内容版本：车表、地图一致才能同房间 */
	inline const TCHAR* ContentVersion() { return TEXT("2.11"); }
#if PLATFORM_MAC
	inline const TCHAR* Platform() { return TEXT("mac"); }
#else
	inline const TCHAR* Platform() { return TEXT("win"); }
#endif

	enum EType : uint8
	{
		Discover = 0x01, Room = 0x02, Join = 0x03, JoinResult = 0x04, Player = 0x05, RoomState = 0x06,
		Leave = 0x07, Ping = 0x08, Pong = 0x09, Car = 0x10, Cars = 0x11,
	};

	enum EFlag : uint8
	{
		FGhost = 1, FLights = 2, FBrake = 4, FHand = 8, FSmoke = 16, FReverse = 32, FFinished = 64, FGrounded = 128,
	};
}

enum class EApexNetPhase : uint8 { Lobby, Loading, Countdown, Race, Results, Free };
enum class EApexNetRole : uint8 { None, Host, Client };

/** 一条车辆状态（60 字节记录），单位：米、米/秒，UE 世界坐标 */
struct FApexNetCarState
{
	uint8 Slot = 0;
	uint8 Flags = 0;
	uint16 Seq = 0;
	uint32 TimeMs = 0;
	FVector Pos = FVector::ZeroVector;
	FVector Fwd = FVector::ForwardVector;
	FVector Up = FVector::UpVector;
	FVector Vel = FVector::ZeroVector;
	float YawRate = 0.0f;     // rad/s，向右转为正
	float SteerDeg = 0.0f;
	float Throttle = 0.0f;
	int32 Rpm = 0;
	int32 Gear = 0;
	int32 Lap = 0;
	float RaceDist = 0.0f;    // 米
	float Skid = 0.0f;        // 0..1

	bool Has(uint8 F) const { return (Flags & F) != 0; }
	void Write(uint8* Out) const;
	bool Read(const uint8* In);
};

/** 房间里的一个玩家 */
struct FApexNetPlayer
{
	int32 Slot = -1;
	uint32 Token = 0;
	FString Name;
	FString Car;
	int32 Paint = 0;
	FString Plat;
	bool bReady = false;
	FString Loaded;
	int32 PingMs = 0;
	int32 FinishMs = -1;
	int32 BestMs = -1;
	int32 Drift = 0;
	int32 Rank = 0;
	bool bDnf = false;

	// 只在房主这边用
	TSharedPtr<FInternetAddr> Addr;
	double LastHeard = 0.0;
	bool bHasCar = false;
	FApexNetCarState LastCar;
	double CarTime = 0.0;
};

/** 房间状态（ROOM_STATE） */
struct FApexNetRoom
{
	uint32 RoomId = 0;
	int32 Rev = 0;
	FString Name;
	FString Map = TEXT("FujiSakura");
	FString Mode = TEXT("race");
	int32 Laps = 3;
	int32 Weather = 0;
	EApexNetPhase Phase = EApexNetPhase::Lobby;
	int32 Max = ApexNet::MaxPlayers;
	TArray<FApexNetPlayer> Players;

	bool IsRace() const { return Mode == TEXT("race"); }
	const FApexNetPlayer* FindSlot(int32 Slot) const { return Players.FindByPredicate([Slot](const FApexNetPlayer& P) { return P.Slot == Slot; }); }
	FApexNetPlayer* FindSlot(int32 Slot) { return Players.FindByPredicate([Slot](const FApexNetPlayer& P) { return P.Slot == Slot; }); }
};

/** 找到的一个房间 */
struct FApexNetRoomInfo
{
	FString Address;    // ip:port
	TSharedPtr<FInternetAddr> Endpoint;
	uint32 RoomId = 0;
	FString Name;
	FString HostName;
	FString Map;
	FString Mode;
	FString Phase;
	FString Plat;
	FString Content;
	int32 Players = 0;
	int32 Max = 8;
	double LastSeen = 0.0;
};

/** 傀儡车在某一时刻的插值结果 */
struct FApexNetSample
{
	FVector Pos = FVector::ZeroVector;   // 米
	FQuat Rot = FQuat::Identity;
	FVector Vel = FVector::ZeroVector;   // 米/秒
	FApexNetCarState Latest;             // 最新一条（灯、转速、打滑等离散量）
	float Age = 0.0f;                    // 最新一条距今秒数
	bool bTeleported = false;            // 位置突变（对方复位了）
};

namespace ApexNet
{
	const TCHAR* PhaseName(EApexNetPhase P);
	EApexNetPhase ParsePhase(const FString& S);
}
