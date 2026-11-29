#include "Net/ApexNetSession.h"
#include "Sockets.h"
#include "SocketSubsystem.h"
#include "IPAddress.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/JsonSerializer.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

// =========================================================================
// 车辆记录 / 小工具
// =========================================================================

namespace
{
	void PutU16(uint8* P, uint16 V) { P[0] = uint8(V & 0xFF); P[1] = uint8(V >> 8); }
	void PutU32(uint8* P, uint32 V) { P[0] = uint8(V); P[1] = uint8(V >> 8); P[2] = uint8(V >> 16); P[3] = uint8(V >> 24); }
	void PutF32(uint8* P, float F) { uint32 U; FMemory::Memcpy(&U, &F, 4); PutU32(P, U); }
	void PutI16(uint8* P, int16 V) { PutU16(P, uint16(V)); }
	uint16 GetU16(const uint8* P) { return uint16(P[0] | (P[1] << 8)); }
	uint32 GetU32(const uint8* P) { return uint32(P[0]) | (uint32(P[1]) << 8) | (uint32(P[2]) << 16) | (uint32(P[3]) << 24); }
	float GetF32(const uint8* P) { const uint32 U = GetU32(P); float F; FMemory::Memcpy(&F, &U, 4); return F; }
	int16 GetI16(const uint8* P) { return int16(GetU16(P)); }
	int16 Unit16(double V) { return int16(FMath::Clamp(FMath::RoundToInt(V * 32767.0), -32767, 32767)); }
	bool Finite(const FVector& V) { return FMath::IsFinite(V.X) && FMath::IsFinite(V.Y) && FMath::IsFinite(V.Z); }

	FString JsonText(const TSharedRef<FJsonObject>& O)
	{
		FString S;
		const TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> W = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&S);
		FJsonSerializer::Serialize(O, W);
		return S;
	}

	TSharedPtr<FJsonObject> ParseJson(const uint8* D, int32 N)
	{
		if (N <= 0) return nullptr;
		const FUTF8ToTCHAR Conv(reinterpret_cast<const ANSICHAR*>(D), N);
		const FString S(Conv.Length(), Conv.Get());
		TSharedPtr<FJsonObject> O;
		const TSharedRef<TJsonReader<TCHAR>> R = TJsonReaderFactory<TCHAR>::Create(S);
		if (FJsonSerializer::Deserialize(R, O) && O.IsValid()) return O;
		return nullptr;
	}

	int32 JInt(const TSharedPtr<FJsonObject>& J, const TCHAR* K, int32 Def)
	{
		double V = 0.0;
		return (J.IsValid() && J->TryGetNumberField(K, V)) ? int32(FMath::Clamp(V, -2147483648.0, 2147483647.0)) : Def;
	}
	uint32 JU32(const TSharedPtr<FJsonObject>& J, const TCHAR* K)
	{
		double V = 0.0;
		return (J.IsValid() && J->TryGetNumberField(K, V)) ? uint32(FMath::Clamp(V, 0.0, 4294967295.0)) : 0u;
	}
	FString JStr(const TSharedPtr<FJsonObject>& J, const TCHAR* K, const FString& Def = FString())
	{
		FString V;
		return (J.IsValid() && J->TryGetStringField(K, V)) ? V : Def;
	}
	bool JBool(const TSharedPtr<FJsonObject>& J, const TCHAR* K, bool Def = false)
	{
		bool V = false;
		return (J.IsValid() && J->TryGetBoolField(K, V)) ? V : Def;
	}

	FString CleanName(const FString& In)
	{
		FString S = In.TrimStartAndEnd();
		S.ReplaceInline(TEXT("\""), TEXT(""));
		if (S.Len() > 16) S = S.Left(16);
		return S.IsEmpty() ? FString(TEXT("玩家")) : S;
	}

	ISocketSubsystem* Sockets() { return ISocketSubsystem::Get(PLATFORM_SOCKETSUBSYSTEM); }

	bool IsPrivateV4(uint32 Ip)
	{
		const uint32 A = Ip >> 24, B = (Ip >> 16) & 0xFF;
		return A == 10 || (A == 172 && B >= 16 && B <= 31) || (A == 192 && B == 168);
	}

	double GClockBase = 0.0;
}

void FApexNetCarState::Write(uint8* Out) const
{
	Out[0] = Slot;
	Out[1] = Flags;
	PutU16(Out + 2, Seq);
	PutU32(Out + 4, TimeMs);
	PutF32(Out + 8, float(Pos.X));
	PutF32(Out + 12, float(Pos.Y));
	PutF32(Out + 16, float(Pos.Z));
	PutI16(Out + 20, Unit16(Fwd.X));
	PutI16(Out + 22, Unit16(Fwd.Y));
	PutI16(Out + 24, Unit16(Fwd.Z));
	PutI16(Out + 26, Unit16(Up.X));
	PutI16(Out + 28, Unit16(Up.Y));
	PutI16(Out + 30, Unit16(Up.Z));
	PutF32(Out + 32, float(Vel.X));
	PutF32(Out + 36, float(Vel.Y));
	PutF32(Out + 40, float(Vel.Z));
	PutF32(Out + 44, YawRate);
	Out[48] = uint8(int8(FMath::Clamp(FMath::RoundToInt(SteerDeg * 2.0f), -127, 127)));
	Out[49] = uint8(FMath::Clamp(FMath::RoundToInt(Throttle * 255.0f), 0, 255));
	PutU16(Out + 50, uint16(FMath::Clamp(Rpm, 0, 65535)));
	Out[52] = uint8(int8(FMath::Clamp(Gear, -127, 127)));
	Out[53] = uint8(FMath::Clamp(Lap, 0, 255));
	PutF32(Out + 54, RaceDist);
	Out[58] = uint8(FMath::Clamp(FMath::RoundToInt(Skid * 255.0f), 0, 255));
	Out[59] = 0;
}

bool FApexNetCarState::Read(const uint8* In)
{
	Slot = In[0];
	Flags = In[1];
	Seq = GetU16(In + 2);
	TimeMs = GetU32(In + 4);
	Pos = FVector(GetF32(In + 8), GetF32(In + 12), GetF32(In + 16));
	Fwd = FVector(GetI16(In + 20), GetI16(In + 22), GetI16(In + 24)) / 32767.0;
	Up = FVector(GetI16(In + 26), GetI16(In + 28), GetI16(In + 30)) / 32767.0;
	Vel = FVector(GetF32(In + 32), GetF32(In + 36), GetF32(In + 40));
	YawRate = GetF32(In + 44);
	SteerDeg = int8(In[48]) * 0.5f;
	Throttle = In[49] / 255.0f;
	Rpm = GetU16(In + 50);
	Gear = int8(In[52]);
	Lap = In[53];
	RaceDist = GetF32(In + 54);
	Skid = In[58] / 255.0f;
	if (!Finite(Pos) || !Finite(Vel) || !FMath::IsFinite(YawRate) || !FMath::IsFinite(RaceDist)) return false;
	if (Slot >= ApexNet::MaxPlayers || Fwd.SizeSquared() < 0.25 || Up.SizeSquared() < 0.25) return false;
	Fwd.Normalize();
	Up.Normalize();
	return true;
}

namespace ApexNet
{
	const TCHAR* PhaseName(EApexNetPhase P)
	{
		switch (P)
		{
		case EApexNetPhase::Loading: return TEXT("loading");
		case EApexNetPhase::Countdown: return TEXT("countdown");
		case EApexNetPhase::Race: return TEXT("race");
		case EApexNetPhase::Results: return TEXT("results");
		case EApexNetPhase::Free: return TEXT("free");
		default: return TEXT("lobby");
		}
	}

	EApexNetPhase ParsePhase(const FString& S)
	{
		if (S == TEXT("loading")) return EApexNetPhase::Loading;
		if (S == TEXT("countdown")) return EApexNetPhase::Countdown;
		if (S == TEXT("race")) return EApexNetPhase::Race;
		if (S == TEXT("results")) return EApexNetPhase::Results;
		if (S == TEXT("free")) return EApexNetPhase::Free;
		return EApexNetPhase::Lobby;
	}
}

// =========================================================================
// 生命周期
// =========================================================================

UApexNetSession* UApexNetSession::Get(const UObject* WorldContext)
{
	const UWorld* W = (WorldContext && GEngine) ? GEngine->GetWorldFromContextObject(WorldContext, EGetWorldErrorMode::ReturnNull) : nullptr;
	UGameInstance* GI = W ? W->GetGameInstance() : nullptr;
	return GI ? GI->GetSubsystem<UApexNetSession>() : nullptr;
}

double UApexNetSession::Now()
{
	return FPlatformTime::Seconds();
}

void UApexNetSession::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	if (GClockBase == 0.0) GClockBase = Now();
	Local.Plat = ApexNet::Platform();
	Local.Name = TEXT("玩家");
	Local.Car = TEXT("HeroCar");
	TickHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UApexNetSession::Tick));
}

void UApexNetSession::Deinitialize()
{
	Leave();
	StopBrowse();
	CloseSocket();
	FTSTicker::GetCoreTicker().RemoveTicker(TickHandle);
	FlushLog();
	Super::Deinitialize();
}

bool UApexNetSession::OpenSocket(bool bHostPort)
{
	CloseSocket();
	ISocketSubsystem* SS = Sockets();
	if (!SS) return false;
	const int32 Tries = bHostPort ? ApexNet::NumPorts : 1;
	for (int32 i = 0; i < Tries; ++i)
	{
		FSocket* S = SS->CreateSocket(NAME_DGram, TEXT("ApexLan"), FNetworkProtocolTypes::IPv4);
		if (!S) return false;
		S->SetNonBlocking(true);
		S->SetBroadcast(true);
		int32 Actual = 0;
		S->SetReceiveBufferSize(512 * 1024, Actual);
		S->SetSendBufferSize(256 * 1024, Actual);
		TSharedRef<FInternetAddr> A = SS->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
		A->SetAnyAddress();
		A->SetPort(bHostPort ? ApexNet::BasePort + i : 0);
		if (S->Bind(*A))
		{
			Socket = S;
			BoundPort = S->GetPortNo();
			LogLine(FString::Printf(TEXT("socket bound port=%d host=%d"), BoundPort, bHostPort ? 1 : 0));
			return true;
		}
		S->Close();
		SS->DestroySocket(S);
	}
	return false;
}

void UApexNetSession::CloseSocket()
{
	if (Socket)
	{
		Socket->Close();
		if (ISocketSubsystem* SS = Sockets()) SS->DestroySocket(Socket);
		Socket = nullptr;
		BoundPort = 0;
	}
}

bool UApexNetSession::TakeEndReason(FString& Out)
{
	if (PendingEndReason.IsEmpty()) return false;
	Out = PendingEndReason;
	PendingEndReason.Reset();
	return true;
}

void UApexNetSession::EndSession(const FString& Reason)
{
	LogLine(FString::Printf(TEXT("end session: %s"), *Reason));
	Role = EApexNetRole::None;
	LocalSlot = -1;
	Room = FApexNetRoom();
	Tracks.Reset();
	HostAddr.Reset();
	GoTime = EndTime = FirstFinishTime = 0.0;
	bGoKnown = false;
	bLocalCarValid = false;
	Local.bReady = false;
	Local.Loaded.Reset();
	ClearRaceResult();
	PendingEndReason = Reason;
	if (!bBrowsing) CloseSocket();
}

void UApexNetSession::Leave()
{
	if (Role == EApexNetRole::None) return;
	const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	if (Role == EApexNetRole::Host)
	{
		J->SetBoolField(TEXT("closed"), true);
		for (int32 k = 0; k < 3; ++k)
		{
			for (const FApexNetPlayer& P : Room.Players)
			{
				if (P.Addr.IsValid()) SendJson(*P.Addr, ApexNet::Leave, J);
			}
		}
	}
	else if (HostAddr.IsValid())
	{
		J->SetNumberField(TEXT("slot"), LocalSlot);
		J->SetNumberField(TEXT("token"), Token);
		for (int32 k = 0; k < 3; ++k) SendJson(*HostAddr, ApexNet::Leave, J);
	}
	EndSession(FString());
	PendingEndReason.Reset();
}

// =========================================================================
// 收发
// =========================================================================

void UApexNetSession::SendRaw(const FInternetAddr& To, uint8 Type, const uint8* Payload, int32 Len)
{
	if (!Socket) return;
	TArray<uint8, TInlineAllocator<1600>> Buf;
	Buf.SetNumUninitialized(ApexNet::HeaderSize + Len);
	Buf[0] = 'A'; Buf[1] = 'P'; Buf[2] = 'X'; Buf[3] = 'D';
	Buf[4] = ApexNet::Proto;
	Buf[5] = Type;
	Buf[6] = 0; Buf[7] = 0;
	if (Len > 0) FMemory::Memcpy(Buf.GetData() + ApexNet::HeaderSize, Payload, Len);
	int32 Sent = 0;
	Socket->SendTo(Buf.GetData(), Buf.Num(), Sent, To);
}

void UApexNetSession::SendJson(const FInternetAddr& To, uint8 Type, const TSharedRef<FJsonObject>& Obj)
{
	const FTCHARToUTF8 U(*JsonText(Obj));
	SendRaw(To, Type, reinterpret_cast<const uint8*>(U.Get()), U.Length());
}

void UApexNetSession::Receive()
{
	if (!Socket) return;
	ISocketSubsystem* SS = Sockets();
	static uint8 Buf[65536];
	uint32 Pending = 0;
	// HandlePacket 里可能结束会话、关掉端口（收到房主关房）：每次循环都要重新判断
	for (int32 Guard = 0; Guard < 1024 && Socket && Socket->HasPendingData(Pending); ++Guard)
	{
		TSharedRef<FInternetAddr> From = SS->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
		int32 Read = 0;
		if (!Socket->RecvFrom(Buf, sizeof(Buf), Read, *From) || Read <= 0) break;
		HandlePacket(Buf, Read, From);
	}
}

void UApexNetSession::HandlePacket(const uint8* Data, int32 Len, const TSharedRef<FInternetAddr>& From)
{
	if (Len < ApexNet::HeaderSize || Data[0] != 'A' || Data[1] != 'P' || Data[2] != 'X' || Data[3] != 'D' || Data[4] != ApexNet::Proto) return;
	const uint8 Type = Data[5];
	const uint8* P = Data + ApexNet::HeaderSize;
	const int32 N = Len - ApexNet::HeaderSize;
	const double T = Now();
	const bool bFromHost = Role == EApexNetRole::Client && HostAddr.IsValid() && *HostAddr == *From;
	if (bFromHost) LastHostHeard = T;

	switch (Type)
	{
	case ApexNet::Discover:
		if (Role == EApexNetRole::Host) HostOnDiscover(From);
		break;
	case ApexNet::Room:
		if (bBrowsing) OnRoomInfo(ParseJson(P, N), From);
		break;
	case ApexNet::Join:
		if (Role == EApexNetRole::Host) HostOnJoin(ParseJson(P, N), From);
		break;
	case ApexNet::JoinResult:
		if (bFromHost) ClientOnJoinResult(ParseJson(P, N));
		break;
	case ApexNet::Player:
		if (Role == EApexNetRole::Host) HostOnPlayer(ParseJson(P, N), From);
		break;
	case ApexNet::RoomState:
		if (bFromHost && LocalSlot >= 0) ClientOnRoomState(ParseJson(P, N));
		break;
	case ApexNet::Leave:
		if (Role == EApexNetRole::Host) HostOnLeave(ParseJson(P, N), From);
		else if (bFromHost)
		{
			const TSharedPtr<FJsonObject> J = ParseJson(P, N);
			if (JBool(J, TEXT("closed"))) EndSession(TEXT("房主关闭了房间"));
			else if (JBool(J, TEXT("kick"))) EndSession(JStr(J, TEXT("reason"), TEXT("你已被移出房间")));
		}
		break;
	case ApexNet::Ping:
		if (Role == EApexNetRole::Host && N >= 4)
		{
			uint8 Out[8];
			FMemory::Memcpy(Out, P, 4);
			PutU32(Out + 4, uint32((T - GClockBase) * 1000.0));
			SendRaw(*From, ApexNet::Pong, Out, 8);
			if (FApexNetPlayer* Pl = HostFindByAddr(*From)) Pl->LastHeard = T;
		}
		break;
	case ApexNet::Pong:
		if (bFromHost && N >= 8)
		{
			const double Sent = GetU32(P) / 1000.0 + GClockBase;
			const double R = FMath::Clamp((T - Sent) * 1000.0, 0.0, 5000.0);
			RttMs = (RttMs <= 0.0) ? R : FMath::Lerp(RttMs, R, 0.25);
		}
		break;
	case ApexNet::Car:
		if (Role == EApexNetRole::Host) HostOnCar(P, N, From);
		break;
	case ApexNet::Cars:
		if (bFromHost && LocalSlot >= 0) ClientOnCars(P, N);
		break;
	default:
		break;
	}
}

bool UApexNetSession::Tick(float Dt)
{
	const double T = Now();
	if (!Socket && (bBrowsing || Role != EApexNetRole::None))
	{
		if (!OpenSocket(Role == EApexNetRole::Host) && Role != EApexNetRole::None)
		{
			EndSession(TEXT("无法打开网络端口（可能被防火墙拦住了）"));
		}
	}
	Receive();
	if (bBrowsing) TickBrowse(T);
	if (Role == EApexNetRole::Host) HostTick(T);
	else if (Role == EApexNetRole::Client) ClientTick(T);
	if (T - RecvRateT >= 1.0)
	{
		RecvRate = RecvCount;
		RecvCount = 0;
		RecvRateT = T;
	}
	if (bLog && T - LogFlushT > 2.0) FlushLog();
	return true;
}

// =========================================================================
// 找房间
// =========================================================================

void UApexNetSession::StartBrowse()
{
	bBrowsing = true;
	Rooms.Reset();
	LastTargetsBuild = -100.0;
	LastBroadcast = -100.0;
	if (!Socket) OpenSocket(Role == EApexNetRole::Host);
}

void UApexNetSession::StopBrowse()
{
	bBrowsing = false;
	if (Role == EApexNetRole::None) CloseSocket();
}

void UApexNetSession::BuildDiscoverTargets()
{
	ISocketSubsystem* SS = Sockets();
	BroadcastTargets.Reset();
	SweepTargets.Reset();
	if (!SS) return;
	auto Make = [SS](uint32 Ip, int32 Port)
	{
		TSharedRef<FInternetAddr> A = SS->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
		A->SetIp(Ip);
		A->SetPort(Port);
		return A;
	};
	TArray<uint32> Mine;
	TArray<TSharedPtr<FInternetAddr>> Adapters;
	if (SS->GetLocalAdapterAddresses(Adapters))
	{
		for (const TSharedPtr<FInternetAddr>& A : Adapters)
		{
			uint32 Ip = 0;
			if (A.IsValid() && A->GetProtocolType() == FNetworkProtocolTypes::IPv4)
			{
				A->GetIp(Ip);
				if (IsPrivateV4(Ip)) Mine.AddUnique(Ip);
			}
		}
	}
	// 192.168 优先（家用路由器），虚拟网卡多的时候只扫前两个网段
	Mine.Sort([](uint32 A, uint32 B) { return ((A >> 24) == 192) > ((B >> 24) == 192); });
	for (int32 p = 0; p < ApexNet::NumPorts; ++p)
	{
		const int32 Port = ApexNet::BasePort + p;
		BroadcastTargets.Add(Make(0xFFFFFFFFu, Port));
		BroadcastTargets.Add(Make(0x7F000001u, Port));
		for (uint32 Ip : Mine) BroadcastTargets.Add(Make((Ip & 0xFFFFFF00u) | 0xFFu, Port));
	}
	for (int32 k = 0; k < FMath::Min(2, Mine.Num()); ++k)
	{
		const uint32 Net = Mine[k] & 0xFFFFFF00u;
		for (uint32 h = 1; h < 255; ++h)
		{
			if ((Net | h) != Mine[k]) SweepTargets.Add(Make(Net | h, ApexNet::BasePort));
		}
	}
	LastTargetsBuild = Now();
}

bool UApexNetSession::AddManualTarget(const FString& Address)
{
	ISocketSubsystem* SS = Sockets();
	if (!SS) return false;
	FString Ip = Address.TrimStartAndEnd(), PortS;
	int32 Port = ApexNet::BasePort;
	if (Ip.Split(TEXT(":"), &Ip, &PortS))
	{
		Port = FCString::Atoi(*PortS);
		if (Port <= 0 || Port > 65535) return false;
	}
	bool bValid = false;
	TSharedRef<FInternetAddr> A = SS->CreateInternetAddr(FNetworkProtocolTypes::IPv4);
	A->SetIp(*Ip, bValid);
	if (!bValid) return false;
	A->SetPort(Port);
	for (const TSharedRef<FInternetAddr>& M : ManualTargets)
	{
		if (*M == *A) return true;
	}
	ManualTargets.Add(A);
	if (!bBrowsing) StartBrowse();
	LastBroadcast = -100.0;
	return true;
}

void UApexNetSession::TickBrowse(double T)
{
	if (!Socket) return;
	if (T - LastTargetsBuild > 10.0) BuildDiscoverTargets();
	const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetStringField(TEXT("c"), ApexNet::ContentVersion());
	const FTCHARToUTF8 U(*JsonText(J));
	if (T - LastBroadcast >= 1.5)
	{
		LastBroadcast = T;
		SweepCursor = 0;
		for (const TSharedRef<FInternetAddr>& A : BroadcastTargets) SendRaw(*A, ApexNet::Discover, reinterpret_cast<const uint8*>(U.Get()), U.Length());
		for (const TSharedRef<FInternetAddr>& A : ManualTargets) SendRaw(*A, ApexNet::Discover, reinterpret_cast<const uint8*>(U.Get()), U.Length());
	}
	// 单播扫网段：分散在 1 秒左右发完（iOS 收不到广播，只能靠这个互相找到）
	for (int32 k = 0; k < 8 && SweepCursor < SweepTargets.Num(); ++k, ++SweepCursor)
	{
		SendRaw(*SweepTargets[SweepCursor], ApexNet::Discover, reinterpret_cast<const uint8*>(U.Get()), U.Length());
	}
	Rooms.RemoveAll([T](const FApexNetRoomInfo& R) { return T - R.LastSeen > 3.5; });
}

void UApexNetSession::OnRoomInfo(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From)
{
	if (!J.IsValid()) return;
	const uint32 Id = JU32(J, TEXT("room"));
	if (Id == 0 || (Role == EApexNetRole::Host && Id == Room.RoomId)) return;
	const FString Addr = From->ToString(true);
	FApexNetRoomInfo* R = Rooms.FindByPredicate([&](const FApexNetRoomInfo& X) { return X.RoomId == Id; });
	if (!R)
	{
		R = &Rooms.AddDefaulted_GetRef();
		R->RoomId = Id;
	}
	// 同一房间可能从 127.0.0.1 和局域网地址各回一次：优先用局域网地址
	if (!R->Endpoint.IsValid() || !Addr.StartsWith(TEXT("127.")))
	{
		R->Address = Addr;
		R->Endpoint = From->Clone();
	}
	R->Name = JStr(J, TEXT("name"));
	R->HostName = JStr(J, TEXT("host_name"));
	R->Map = JStr(J, TEXT("map"));
	R->Mode = JStr(J, TEXT("mode"));
	R->Phase = JStr(J, TEXT("phase"));
	R->Plat = JStr(J, TEXT("plat"));
	R->Content = JStr(J, TEXT("c"));
	R->Players = JInt(J, TEXT("players"), 0);
	R->Max = JInt(J, TEXT("max"), 8);
	R->LastSeen = Now();
}

// =========================================================================
// 房主
// =========================================================================

bool UApexNetSession::HostRoom(const FString& RoomName, const FString& MapId, const FString& Mode, int32 Weather)
{
	Leave();
	Role = EApexNetRole::Host;
	if (!OpenSocket(true))
	{
		Role = EApexNetRole::None;
		PendingEndReason = TEXT("无法打开网络端口 47820–47827（可能被防火墙拦住了）");
		return false;
	}
	const double T = Now();
	Room = FApexNetRoom();
	Room.RoomId = (uint32(FMath::Rand()) << 16 ^ uint32(FMath::Rand()) ^ uint32(FPlatformTime::Cycles())) | 1u;
	Room.Name = RoomName.IsEmpty() ? FString::Printf(TEXT("%s 的房间"), *Local.Name) : RoomName;
	Room.Map = MapId;
	Room.Mode = (Mode == TEXT("free") || MapId == TEXT("TrainingPark")) ? TEXT("free") : TEXT("race");
	Room.Weather = FMath::Clamp(Weather, 0, 2);
	Room.Phase = EApexNetPhase::Lobby;
	Room.Rev = 1;
	LocalSlot = 0;
	Token = uint32(FMath::Rand()) ^ (uint32(FMath::Rand()) << 15) ^ 0x5A5A0000u;
	FApexNetPlayer P = Local;
	P.Slot = 0;
	P.Token = Token;
	P.LastHeard = T;
	Room.Players.Add(P);
	Tracks.Reset();
	PhaseStart = T;
	bStateDirty = true;
	RaceId = 0;
	LogLine(FString::Printf(TEXT("host room id=%u map=%s mode=%s port=%d"), Room.RoomId, *Room.Map, *Room.Mode, BoundPort));
	return true;
}

void UApexNetSession::HostSetConfig(const FString& MapId, const FString& Mode, int32 Weather)
{
	if (Role != EApexNetRole::Host || Room.Phase != EApexNetPhase::Lobby) return;
	Room.Map = MapId;
	Room.Mode = (Mode == TEXT("free") || MapId == TEXT("TrainingPark")) ? TEXT("free") : TEXT("race");
	Room.Weather = FMath::Clamp(Weather, 0, 2);
	Touch();
}

bool UApexNetSession::HostStart()
{
	if (Role != EApexNetRole::Host || Room.Phase != EApexNetPhase::Lobby) return false;
	++RaceId;
	for (FApexNetPlayer& P : Room.Players)
	{
		P.Loaded.Reset();
		P.FinishMs = P.BestMs = -1;
		P.Drift = 0;
		P.Rank = 0;
		P.bDnf = false;
		P.bHasCar = false;
	}
	Local.Loaded.Reset();
	ClearRaceResult();
	HostSetPhase(EApexNetPhase::Loading);
	return true;
}

void UApexNetSession::HostReturnToLobby()
{
	if (Role != EApexNetRole::Host || Room.Phase == EApexNetPhase::Lobby) return;
	HostSetPhase(EApexNetPhase::Lobby);
}

void UApexNetSession::HostSetPhase(EApexNetPhase NewPhase)
{
	const double T = Now();
	LogLine(FString::Printf(TEXT("phase %s -> %s"), ApexNet::PhaseName(Room.Phase), ApexNet::PhaseName(NewPhase)));
	Room.Phase = NewPhase;
	PhaseStart = T;
	switch (NewPhase)
	{
	case EApexNetPhase::Countdown:
		GoTime = T + 4.0;
		break;
	case EApexNetPhase::Free:
		GoTime = T;
		break;
	case EApexNetPhase::Results:
		HostComputeRanks();
		EndTime = 0.0;
		break;
	case EApexNetPhase::Lobby:
	case EApexNetPhase::Loading:
		GoTime = EndTime = FirstFinishTime = 0.0;
		break;
	default:
		break;
	}
	Touch();
}

FApexNetPlayer* UApexNetSession::HostFindByAddr(const FInternetAddr& A)
{
	return Room.Players.FindByPredicate([&A](const FApexNetPlayer& P) { return P.Addr.IsValid() && *P.Addr == A; });
}

void UApexNetSession::HostKick(int32 Slot, const FString& Reason)
{
	const int32 Idx = Room.Players.IndexOfByPredicate([Slot](const FApexNetPlayer& P) { return P.Slot == Slot; });
	if (Idx == INDEX_NONE || Slot == 0) return;
	if (Room.Players[Idx].Addr.IsValid())
	{
		const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
		J->SetBoolField(TEXT("kick"), true);
		J->SetStringField(TEXT("reason"), Reason);
		SendJson(*Room.Players[Idx].Addr, ApexNet::Leave, J);
		SendJson(*Room.Players[Idx].Addr, ApexNet::Leave, J);
	}
	LogLine(FString::Printf(TEXT("kick slot=%d %s"), Slot, *Reason));
	Room.Players.RemoveAt(Idx);
	Tracks.Remove(Slot);
	Touch();
}

void UApexNetSession::HostComputeRanks()
{
	TArray<FApexNetPlayer*> Arr;
	for (FApexNetPlayer& P : Room.Players) Arr.Add(&P);
	Arr.Sort([](const FApexNetPlayer& A, const FApexNetPlayer& B)
	{
		const bool FA = A.FinishMs >= 0, FB = B.FinishMs >= 0;
		if (FA != FB) return FA;
		if (FA) return A.FinishMs < B.FinishMs;
		const float DA = A.bHasCar ? A.LastCar.RaceDist : -1e9f, DB = B.bHasCar ? B.LastCar.RaceDist : -1e9f;
		return DA > DB;
	});
	for (int32 i = 0; i < Arr.Num(); ++i)
	{
		Arr[i]->Rank = i + 1;
		Arr[i]->bDnf = (Room.Phase == EApexNetPhase::Results) && Arr[i]->FinishMs < 0;
	}
}

void UApexNetSession::HostTick(double T)
{
	// 房主自己就是槽 0
	if (FApexNetPlayer* Me = Room.FindSlot(0))
	{
		const bool bChanged = Me->Name != Local.Name || Me->Car != Local.Car || Me->Paint != Local.Paint || Me->bReady != Local.bReady
			|| Me->Loaded != Local.Loaded || Me->FinishMs != Local.FinishMs || Me->BestMs != Local.BestMs || Me->Drift != Local.Drift;
		Me->Name = Local.Name;
		Me->Car = Local.Car;
		Me->Paint = Local.Paint;
		Me->Plat = Local.Plat;
		Me->bReady = Local.bReady;
		Me->Loaded = Local.Loaded;
		Me->FinishMs = Local.FinishMs;
		Me->BestMs = Local.BestMs;
		Me->Drift = Local.Drift;
		Me->LastHeard = T;
		if (bChanged) Touch();
	}

	// 掉线
	for (int32 i = Room.Players.Num() - 1; i >= 0; --i)
	{
		const FApexNetPlayer& P = Room.Players[i];
		if (P.Slot == 0) continue;
		const bool bLoadingNow = Room.Phase == EApexNetPhase::Loading || (Room.Phase != EApexNetPhase::Lobby && P.Loaded != Room.Map);
		if (T - P.LastHeard > (bLoadingNow ? 30.0 : 8.0))
		{
			LogLine(FString::Printf(TEXT("timeout slot=%d"), P.Slot));
			Tracks.Remove(P.Slot);
			Room.Players.RemoveAt(i);
			Touch();
		}
	}

	// 状态机
	switch (Room.Phase)
	{
	case EApexNetPhase::Loading:
	{
		bool bAll = true;
		for (const FApexNetPlayer& P : Room.Players) bAll &= (P.Loaded == Room.Map);
		if (bAll)
		{
			HostSetPhase(Room.IsRace() ? EApexNetPhase::Countdown : EApexNetPhase::Free);
		}
		else if (T - PhaseStart > 40.0)
		{
			TArray<int32> Late;
			for (const FApexNetPlayer& P : Room.Players) if (P.Slot != 0 && P.Loaded != Room.Map) Late.Add(P.Slot);
			for (int32 S : Late) HostKick(S, TEXT("加载地图超时"));
		}
		break;
	}
	case EApexNetPhase::Countdown:
		if (T >= GoTime) HostSetPhase(EApexNetPhase::Race);
		break;
	case EApexNetPhase::Race:
	{
		int32 Done = 0;
		for (const FApexNetPlayer& P : Room.Players) if (P.FinishMs >= 0) ++Done;
		if (Done > 0 && FirstFinishTime <= 0.0)
		{
			FirstFinishTime = T;
			EndTime = T + 60.0;
			Touch();
		}
		HostComputeRanks();
		if (Done == Room.Players.Num() || (EndTime > 0.0 && T >= EndTime))
		{
			HostSetPhase(EApexNetPhase::Results);
		}
		break;
	}
	default:
		break;
	}

	if (bStateDirty || T - LastStateSend >= 0.5) HostBroadcastState();
	if (T - LastCarsSend >= 1.0 / 30.0) HostSendCars();
}

TSharedRef<FJsonObject> UApexNetSession::RoomSummaryJson() const
{
	const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetNumberField(TEXT("room"), Room.RoomId);
	J->SetStringField(TEXT("name"), Room.Name);
	J->SetStringField(TEXT("host_name"), Local.Name);
	J->SetStringField(TEXT("map"), Room.Map);
	J->SetStringField(TEXT("mode"), Room.Mode);
	J->SetNumberField(TEXT("laps"), Room.Laps);
	J->SetStringField(TEXT("phase"), ApexNet::PhaseName(Room.Phase));
	J->SetNumberField(TEXT("players"), Room.Players.Num());
	J->SetNumberField(TEXT("max"), Room.Max);
	J->SetStringField(TEXT("c"), ApexNet::ContentVersion());
	J->SetNumberField(TEXT("port"), BoundPort);
	J->SetStringField(TEXT("plat"), ApexNet::Platform());
	return J;
}

TSharedRef<FJsonObject> UApexNetSession::RoomStateJson(double T) const
{
	const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetNumberField(TEXT("room"), Room.RoomId);
	J->SetNumberField(TEXT("rev"), Room.Rev);
	J->SetNumberField(TEXT("race"), RaceId);
	J->SetStringField(TEXT("name"), Room.Name);
	J->SetStringField(TEXT("map"), Room.Map);
	J->SetStringField(TEXT("mode"), Room.Mode);
	J->SetNumberField(TEXT("laps"), Room.Laps);
	J->SetNumberField(TEXT("weather"), Room.Weather);
	J->SetStringField(TEXT("phase"), ApexNet::PhaseName(Room.Phase));
	int32 GoMs = 0;
	if (Room.Phase == EApexNetPhase::Countdown) GoMs = FMath::Max(0, FMath::RoundToInt((GoTime - T) * 1000.0));
	else if (Room.Phase == EApexNetPhase::Race || Room.Phase == EApexNetPhase::Free) GoMs = -FMath::RoundToInt((T - GoTime) * 1000.0);
	J->SetNumberField(TEXT("go_ms"), GoMs);
	J->SetNumberField(TEXT("end_ms"), EndTime > 0.0 ? FMath::Max(0, FMath::RoundToInt((EndTime - T) * 1000.0)) : -1);
	J->SetNumberField(TEXT("max"), Room.Max);
	TArray<TSharedPtr<FJsonValue>> Arr;
	for (const FApexNetPlayer& P : Room.Players)
	{
		const TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
		O->SetNumberField(TEXT("slot"), P.Slot);
		O->SetStringField(TEXT("name"), P.Name);
		O->SetStringField(TEXT("car"), P.Car);
		O->SetNumberField(TEXT("paint"), P.Paint);
		O->SetStringField(TEXT("plat"), P.Plat);
		O->SetBoolField(TEXT("ready"), P.bReady);
		O->SetStringField(TEXT("loaded"), P.Loaded);
		O->SetNumberField(TEXT("ping"), P.PingMs);
		O->SetNumberField(TEXT("finish_ms"), P.FinishMs);
		O->SetNumberField(TEXT("best_ms"), P.BestMs);
		O->SetNumberField(TEXT("drift"), P.Drift);
		O->SetNumberField(TEXT("rank"), P.Rank);
		O->SetBoolField(TEXT("dnf"), P.bDnf);
		Arr.Add(MakeShared<FJsonValueObject>(O));
	}
	J->SetArrayField(TEXT("players"), Arr);
	return J;
}

void UApexNetSession::HostBroadcastState()
{
	const double T = Now();
	const TSharedRef<FJsonObject> J = RoomStateJson(T);
	const FTCHARToUTF8 U(*JsonText(J));
	for (const FApexNetPlayer& P : Room.Players)
	{
		if (P.Addr.IsValid()) SendRaw(*P.Addr, ApexNet::RoomState, reinterpret_cast<const uint8*>(U.Get()), U.Length());
	}
	LastStateSend = T;
	bStateDirty = false;
}

void UApexNetSession::HostSendCars()
{
	const double T = Now();
	LastCarsSend = T;
	uint8 Buf[1 + ApexNet::MaxPlayers * ApexNet::CarRecordSize];
	int32 Count = 0;
	for (const FApexNetPlayer& P : Room.Players)
	{
		if (P.bHasCar && T - P.CarTime < 2.0 && Count < ApexNet::MaxPlayers)
		{
			P.LastCar.Write(Buf + 1 + Count * ApexNet::CarRecordSize);
			++Count;
		}
	}
	if (Count == 0) return;
	Buf[0] = uint8(Count);
	for (const FApexNetPlayer& P : Room.Players)
	{
		if (P.Addr.IsValid()) SendRaw(*P.Addr, ApexNet::Cars, Buf, 1 + Count * ApexNet::CarRecordSize);
	}
}

void UApexNetSession::HostOnDiscover(const TSharedRef<FInternetAddr>& From)
{
	SendJson(*From, ApexNet::Room, RoomSummaryJson());
}

void UApexNetSession::HostOnJoin(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From)
{
	if (!J.IsValid()) return;
	const double T = Now();
	const uint32 Tok = JU32(J, TEXT("token"));
	const TSharedRef<FJsonObject> R = MakeShared<FJsonObject>();
	R->SetNumberField(TEXT("token"), Tok);
	auto Reject = [&](const TCHAR* Why)
	{
		R->SetBoolField(TEXT("ok"), false);
		R->SetStringField(TEXT("reason"), Why);
		SendJson(*From, ApexNet::JoinResult, R);
		LogLine(FString::Printf(TEXT("reject join %s: %s"), *From->ToString(true), Why));
	};
	if (FApexNetPlayer* Existing = Room.Players.FindByPredicate([Tok](const FApexNetPlayer& P) { return P.Token == Tok && P.Slot != 0; }))
	{
		Existing->Addr = From;
		Existing->LastHeard = T;
		R->SetBoolField(TEXT("ok"), true);
		R->SetNumberField(TEXT("slot"), Existing->Slot);
		SendJson(*From, ApexNet::JoinResult, R);
		return;
	}
	if (JStr(J, TEXT("c")) != ApexNet::ContentVersion()) { Reject(TEXT("version")); return; }
	if (Room.Phase != EApexNetPhase::Lobby && Room.Phase != EApexNetPhase::Free) { Reject(TEXT("racing")); return; }
	if (Room.Players.Num() >= Room.Max) { Reject(TEXT("full")); return; }
	int32 Slot = 1;
	while (Room.FindSlot(Slot)) ++Slot;
	if (Slot >= ApexNet::MaxPlayers) { Reject(TEXT("full")); return; }
	FApexNetPlayer P;
	P.Slot = Slot;
	P.Token = Tok;
	P.Name = CleanName(JStr(J, TEXT("name")));
	P.Car = JStr(J, TEXT("car"), TEXT("HeroCar"));
	P.Paint = JInt(J, TEXT("paint"), 0);
	P.Plat = JStr(J, TEXT("plat"));
	P.Addr = From;
	P.LastHeard = T;
	Room.Players.Add(P);
	Room.Players.Sort([](const FApexNetPlayer& A, const FApexNetPlayer& B) { return A.Slot < B.Slot; });
	R->SetBoolField(TEXT("ok"), true);
	R->SetNumberField(TEXT("slot"), Slot);
	SendJson(*From, ApexNet::JoinResult, R);
	LogLine(FString::Printf(TEXT("join slot=%d name=%s from %s"), Slot, *P.Name, *From->ToString(true)));
	Touch();
}

void UApexNetSession::HostOnPlayer(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From)
{
	if (!J.IsValid()) return;
	const uint32 Tok = JU32(J, TEXT("token"));
	FApexNetPlayer* P = Room.Players.FindByPredicate([Tok](const FApexNetPlayer& X) { return X.Token == Tok && X.Slot != 0; });
	if (!P) return;
	P->LastHeard = Now();
	P->Addr = From;
	P->PingMs = JInt(J, TEXT("ping"), P->PingMs);
	const FString Name = CleanName(JStr(J, TEXT("name"), P->Name));
	const FString Car = JStr(J, TEXT("car"), P->Car);
	const int32 Paint = JInt(J, TEXT("paint"), P->Paint);
	const bool bReady = JBool(J, TEXT("ready"), P->bReady);
	bool bChanged = Name != P->Name || Car != P->Car || Paint != P->Paint || bReady != P->bReady;
	P->Name = Name;
	P->Car = Car;
	P->Paint = Paint;
	P->bReady = bReady;
	// 加载 / 成绩只认当前这一局（旧包里的成绩不能算进新一局）
	if (JInt(J, TEXT("race"), -1) == RaceId && Room.Phase != EApexNetPhase::Lobby)
	{
		const FString Loaded = JStr(J, TEXT("loaded"));
		const int32 Fin = JInt(J, TEXT("finish_ms"), -1);
		const int32 Best = JInt(J, TEXT("best_ms"), -1);
		const int32 Drift = JInt(J, TEXT("drift"), 0);
		const bool bRaceData = Room.Phase == EApexNetPhase::Race || Room.Phase == EApexNetPhase::Results;
		bChanged |= Loaded != P->Loaded || (bRaceData && (Fin != P->FinishMs || Best != P->BestMs || Drift != P->Drift));
		P->Loaded = Loaded;
		if (bRaceData && Room.Phase != EApexNetPhase::Results)
		{
			P->FinishMs = Fin;
			P->BestMs = Best;
			P->Drift = Drift;
		}
	}
	if (bChanged) Touch();
}

void UApexNetSession::HostOnCar(const uint8* Data, int32 Len, const TSharedRef<FInternetAddr>& From)
{
	if (Len < ApexNet::CarRecordSize) return;
	FApexNetPlayer* P = HostFindByAddr(*From);
	if (!P) return;
	FApexNetCarState S;
	if (!S.Read(Data)) return;
	S.Slot = uint8(P->Slot);
	const double T = Now();
	P->LastHeard = T;
	if (P->bHasCar && int16(S.Seq - P->LastCar.Seq) <= 0) return;
	P->LastCar = S;
	P->bHasCar = true;
	P->CarTime = T;
	AddRemote(S, T);
}

void UApexNetSession::HostOnLeave(const TSharedPtr<FJsonObject>& J, const TSharedRef<FInternetAddr>& From)
{
	const uint32 Tok = JU32(J, TEXT("token"));
	const int32 Idx = Room.Players.IndexOfByPredicate([&](const FApexNetPlayer& P) { return P.Slot != 0 && (P.Token == Tok || (P.Addr.IsValid() && *P.Addr == *From)); });
	if (Idx == INDEX_NONE) return;
	LogLine(FString::Printf(TEXT("leave slot=%d"), Room.Players[Idx].Slot));
	Tracks.Remove(Room.Players[Idx].Slot);
	Room.Players.RemoveAt(Idx);
	Touch();
}

// =========================================================================
// 客户端
// =========================================================================

void UApexNetSession::JoinRoom(const FApexNetRoomInfo& Info)
{
	if (!Info.Endpoint.IsValid()) return;
	Leave();
	Role = EApexNetRole::Client;
	LocalSlot = -1;
	Token = (uint32(FMath::Rand()) << 16) ^ uint32(FMath::Rand()) ^ uint32(FPlatformTime::Cycles()) ^ 0xA5000000u;
	if (Token == 0) Token = 1;
	HostAddr = Info.Endpoint->Clone();
	if (!Socket && !OpenSocket(false))
	{
		EndSession(TEXT("无法打开网络端口"));
		return;
	}
	const double T = Now();
	JoinStart = T;
	LastJoinSend = -100.0;
	LastHostHeard = T;
	RttMs = 0.0;
	bSeenSelf = false;
	Room = FApexNetRoom();
	Room.Name = Info.Name;
	Room.Map = Info.Map;
	Room.Mode = Info.Mode;
	Tracks.Reset();
	bBrowsing = false;
	LogLine(FString::Printf(TEXT("join -> %s"), *Info.Address));
}

TSharedRef<FJsonObject> UApexNetSession::PlayerJson() const
{
	const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetNumberField(TEXT("slot"), LocalSlot);
	J->SetNumberField(TEXT("token"), Token);
	J->SetNumberField(TEXT("race"), RaceId);
	J->SetStringField(TEXT("name"), Local.Name);
	J->SetStringField(TEXT("car"), Local.Car);
	J->SetNumberField(TEXT("paint"), Local.Paint);
	J->SetStringField(TEXT("plat"), Local.Plat);
	J->SetBoolField(TEXT("ready"), Local.bReady);
	J->SetStringField(TEXT("loaded"), Local.Loaded);
	J->SetNumberField(TEXT("ping"), FMath::RoundToInt(RttMs));
	J->SetNumberField(TEXT("finish_ms"), Local.FinishMs);
	J->SetNumberField(TEXT("best_ms"), Local.BestMs);
	J->SetNumberField(TEXT("drift"), Local.Drift);
	return J;
}

void UApexNetSession::ClientSendPlayer()
{
	if (!HostAddr.IsValid() || LocalSlot < 0) return;
	SendJson(*HostAddr, ApexNet::Player, PlayerJson());
	LastPlayerSend = Now();
	bPlayerDirty = false;
}

void UApexNetSession::ClientTick(double T)
{
	if (!HostAddr.IsValid())
	{
		EndSession(TEXT("房间地址无效"));
		return;
	}
	if (LocalSlot < 0)
	{
		if (T - LastJoinSend >= 0.3)
		{
			LastJoinSend = T;
			const TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
			J->SetNumberField(TEXT("token"), Token);
			J->SetStringField(TEXT("name"), Local.Name);
			J->SetStringField(TEXT("car"), Local.Car);
			J->SetNumberField(TEXT("paint"), Local.Paint);
			J->SetStringField(TEXT("plat"), Local.Plat);
			J->SetStringField(TEXT("c"), ApexNet::ContentVersion());
			SendJson(*HostAddr, ApexNet::Join, J);
		}
		if (T - JoinStart > 5.0) EndSession(TEXT("连接房间超时：确认在同一个局域网，防火墙放行了游戏"));
		return;
	}
	const double Limit = (Room.Phase == EApexNetPhase::Loading) ? 30.0 : 8.0;
	if (T - LastHostHeard > Limit)
	{
		EndSession(TEXT("和房主的连接断开了"));
		return;
	}
	if (bPlayerDirty || T - LastPlayerSend >= 0.5) ClientSendPlayer();
	if (T - LastPingSend >= 1.0)
	{
		LastPingSend = T;
		uint8 B[4];
		PutU32(B, uint32((T - GClockBase) * 1000.0));
		SendRaw(*HostAddr, ApexNet::Ping, B, 4);
	}
}

void UApexNetSession::ClientOnJoinResult(const TSharedPtr<FJsonObject>& J)
{
	if (!J.IsValid() || LocalSlot >= 0 || JU32(J, TEXT("token")) != Token) return;
	if (JBool(J, TEXT("ok")))
	{
		LocalSlot = JInt(J, TEXT("slot"), -1);
		LastHostHeard = Now();
		bPlayerDirty = true;
		LogLine(FString::Printf(TEXT("joined slot=%d"), LocalSlot));
		return;
	}
	const FString Why = JStr(J, TEXT("reason"));
	if (Why == TEXT("full")) EndSession(TEXT("房间已满（最多 8 人）"));
	else if (Why == TEXT("version")) EndSession(TEXT("游戏版本不同，不能一起玩（都更新到同一版本）"));
	else if (Why == TEXT("racing")) EndSession(TEXT("房间正在比赛，结束后再加入"));
	else EndSession(TEXT("房间已关闭"));
}

void UApexNetSession::ClientOnRoomState(const TSharedPtr<FJsonObject>& J)
{
	if (!J.IsValid()) return;
	const double T = Now();
	FApexNetRoom R;
	R.RoomId = JU32(J, TEXT("room"));
	R.Rev = JInt(J, TEXT("rev"), 0);
	R.Name = JStr(J, TEXT("name"));
	R.Map = JStr(J, TEXT("map"), TEXT("FujiSakura"));
	R.Mode = JStr(J, TEXT("mode"), TEXT("race"));
	R.Laps = JInt(J, TEXT("laps"), 3);
	R.Weather = JInt(J, TEXT("weather"), 0);
	R.Phase = ApexNet::ParsePhase(JStr(J, TEXT("phase")));
	R.Max = JInt(J, TEXT("max"), 8);
	const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
	if (J->TryGetArrayField(TEXT("players"), Arr))
	{
		for (const TSharedPtr<FJsonValue>& V : *Arr)
		{
			const TSharedPtr<FJsonObject> O = V.IsValid() ? V->AsObject() : nullptr;
			if (!O.IsValid()) continue;
			FApexNetPlayer P;
			P.Slot = JInt(O, TEXT("slot"), -1);
			P.Name = JStr(O, TEXT("name"));
			P.Car = JStr(O, TEXT("car"));
			P.Paint = JInt(O, TEXT("paint"), 0);
			P.Plat = JStr(O, TEXT("plat"));
			P.bReady = JBool(O, TEXT("ready"));
			P.Loaded = JStr(O, TEXT("loaded"));
			P.PingMs = JInt(O, TEXT("ping"), 0);
			P.FinishMs = JInt(O, TEXT("finish_ms"), -1);
			P.BestMs = JInt(O, TEXT("best_ms"), -1);
			P.Drift = JInt(O, TEXT("drift"), 0);
			P.Rank = JInt(O, TEXT("rank"), 0);
			P.bDnf = JBool(O, TEXT("dnf"));
			if (P.Slot >= 0 && P.Slot < ApexNet::MaxPlayers) R.Players.Add(P);
		}
	}
	const bool bMe = R.FindSlot(LocalSlot) != nullptr;
	if (!bMe)
	{
		if (bSeenSelf) EndSession(TEXT("你已被移出房间"));
		return;
	}
	bSeenSelf = true;
	const int32 NewRace = JInt(J, TEXT("race"), RaceId);
	if (NewRace != RaceId)
	{
		RaceId = NewRace;
		bPlayerDirty = true;
	}
	const int32 GoMs = JInt(J, TEXT("go_ms"), 0);
	if (R.Phase == EApexNetPhase::Countdown || R.Phase == EApexNetPhase::Race || R.Phase == EApexNetPhase::Free)
	{
		const double Cand = T + GoMs / 1000.0 - RttMs / 2000.0;
		if (!bGoKnown || FMath::Abs(Cand - GoTime) > 0.05)
		{
			// 比赛中只在误差很大时才改（避免已经出发后时间来回跳）
			if (!bGoKnown || R.Phase == EApexNetPhase::Countdown || FMath::Abs(Cand - GoTime) > 0.5) GoTime = Cand;
			bGoKnown = true;
		}
	}
	else
	{
		bGoKnown = false;
		GoTime = 0.0;
	}
	const int32 EndMs = JInt(J, TEXT("end_ms"), -1);
	EndTime = EndMs >= 0 ? T + EndMs / 1000.0 : 0.0;
	if (R.Phase != Room.Phase) LogLine(FString::Printf(TEXT("phase %s -> %s (go %.3f)"), ApexNet::PhaseName(Room.Phase), ApexNet::PhaseName(R.Phase), GoTime - T));
	// 不在房间里的人的轨迹丢掉
	for (auto It = Tracks.CreateIterator(); It; ++It)
	{
		if (!R.FindSlot(It.Key())) It.RemoveCurrent();
	}
	Room = MoveTemp(R);
}

void UApexNetSession::ClientOnCars(const uint8* Data, int32 Len)
{
	if (Len < 1) return;
	const int32 Count = Data[0];
	if (Len < 1 + Count * ApexNet::CarRecordSize) return;
	const double T = Now();
	for (int32 i = 0; i < Count; ++i)
	{
		FApexNetCarState S;
		if (!S.Read(Data + 1 + i * ApexNet::CarRecordSize)) continue;
		if (S.Slot == LocalSlot) continue;
		AddRemote(S, T);
	}
}

// =========================================================================
// 本地玩家
// =========================================================================

void UApexNetSession::SetLocalProfile(const FString& Name, const FString& Car, int32 Paint)
{
	const FString N = CleanName(Name);
	if (N != Local.Name || Car != Local.Car || Paint != Local.Paint)
	{
		Local.Name = N;
		Local.Car = Car;
		Local.Paint = Paint;
		bPlayerDirty = true;
	}
}

void UApexNetSession::SetReady(bool bReady)
{
	if (Local.bReady != bReady)
	{
		Local.bReady = bReady;
		bPlayerDirty = true;
	}
}

void UApexNetSession::SetLoaded(const FString& MapId)
{
	if (Local.Loaded != MapId)
	{
		Local.Loaded = MapId;
		bPlayerDirty = true;
		LogLine(FString::Printf(TEXT("loaded=%s"), *MapId));
	}
}

void UApexNetSession::SetFinish(int32 FinishMs, int32 BestMs, int32 Drift)
{
	Local.FinishMs = FinishMs;
	Local.BestMs = BestMs;
	Local.Drift = Drift;
	bPlayerDirty = true;
	LogLine(FString::Printf(TEXT("finish %d ms best %d drift %d"), FinishMs, BestMs, Drift));
}

void UApexNetSession::ClearRaceResult()
{
	Local.FinishMs = -1;
	Local.BestMs = -1;
	Local.Drift = 0;
	bPlayerDirty = true;
}

void UApexNetSession::SubmitLocalCar(const FApexNetCarState& State)
{
	if (!IsActive()) return;
	const double T = Now();
	// 房主：自己的记录每帧都更新，CARS 每次发的都是最新的（不再多等一个发送周期）
	if (Role != EApexNetRole::Host && T - LastCarSend < 1.0 / 30.0) return;
	LastCarSend = T;
	LocalCar = State;
	LocalCar.Slot = uint8(FMath::Max(0, LocalSlot));
	LocalCar.Seq = ++CarSeq;
	LocalCar.TimeMs = uint32((T - GClockBase) * 1000.0);
	bLocalCarValid = true;
	if (Role == EApexNetRole::Host)
	{
		if (FApexNetPlayer* Me = Room.FindSlot(0))
		{
			Me->LastCar = LocalCar;
			Me->bHasCar = true;
			Me->CarTime = T;
		}
	}
	else if (HostAddr.IsValid())
	{
		uint8 B[ApexNet::CarRecordSize];
		LocalCar.Write(B);
		SendRaw(*HostAddr, ApexNet::Car, B, ApexNet::CarRecordSize);
	}
}

FString UApexNetSession::GetLocalAddressText() const
{
	ISocketSubsystem* SS = Sockets();
	TArray<TSharedPtr<FInternetAddr>> Adapters;
	if (SS && SS->GetLocalAdapterAddresses(Adapters))
	{
		// 家用路由多是 192.168.x，其次 10.x；172.16–31 常是 Docker / WSL 之类的虚拟网卡，放最后（和移动版 Net.local_ipv4 同一顺序）
		FString Best;
		int32 BestRank = 99;
		for (const TSharedPtr<FInternetAddr>& A : Adapters)
		{
			uint32 Ip = 0;
			if (!A.IsValid() || A->GetProtocolType() != FNetworkProtocolTypes::IPv4) continue;
			A->GetIp(Ip);
			if (!IsPrivateV4(Ip)) continue;
			const int32 Rank = ((Ip >> 16) == 0xC0A8) ? 0 : ((Ip >> 24) == 10 ? 1 : 2);
			if (Rank < BestRank)
			{
				BestRank = Rank;
				Best = FString::Printf(TEXT("%u.%u.%u.%u"), Ip >> 24, (Ip >> 16) & 0xFF, (Ip >> 8) & 0xFF, Ip & 0xFF);
			}
		}
		// 只有房主的端口有意义（别人要连它）；不是默认端口时才带上
		if (!Best.IsEmpty()) return (Role == EApexNetRole::Host && BoundPort > 0 && BoundPort != ApexNet::BasePort) ? FString::Printf(TEXT("%s:%d"), *Best, BoundPort) : Best;
	}
	return TEXT("127.0.0.1");
}

// =========================================================================
// 远端车：时钟对齐 + 插值 / 外推
// =========================================================================

void UApexNetSession::AddRemote(const FApexNetCarState& S, double RecvT)
{
	++RecvCount;
	FTrack& Tr = Tracks.FindOrAdd(S.Slot);
	if (Tr.bHas && int16(S.Seq - Tr.LastSeq) <= 0) return;
	const double SenderT = S.TimeMs / 1000.0;
	const double Off = RecvT - SenderT;
	// 对方重开了游戏（时钟跳了）：整条轨迹重来
	if (Tr.bHas && FMath::Abs(Off - FMath::Min(Tr.OffMin, Tr.OffPrev)) > 10.0)
	{
		Tr = FTrack();
	}
	Tr.bHas = true;
	Tr.LastSeq = S.Seq;
	if (RecvT - Tr.OffWinStart > 2.0)
	{
		Tr.OffPrev = Tr.OffMin;
		Tr.OffMin = Off;
		Tr.OffWinStart = RecvT;
	}
	else
	{
		Tr.OffMin = FMath::Min(Tr.OffMin, Off);
	}
	if (Tr.Snaps.Num() > 0)
	{
		const FApexNetCarState& Prev = Tr.Snaps.Last().Value;
		if (FVector::Dist(Prev.Pos, S.Pos) > 8.0 + Prev.Vel.Size() * (SenderT - Tr.Snaps.Last().Key) * 1.5)
		{
			Tr.Snaps.Reset();
			Tr.Teleport = SenderT;
		}
	}
	Tr.Snaps.Emplace(SenderT, S);
	if (Tr.Snaps.Num() > 40) Tr.Snaps.RemoveAt(0, Tr.Snaps.Num() - 40, EAllowShrinking::No);
	if (bLog && (S.Seq % 30) == 0)
	{
		LogLine(FString::Printf(TEXT("recv slot=%d seq=%u pos=(%.2f,%.2f,%.2f) v=%.1f off=%.4f"), S.Slot, S.Seq, S.Pos.X, S.Pos.Y, S.Pos.Z, S.Vel.Size(), Off));
	}
}

bool UApexNetSession::SampleRemote(int32 Slot, double AtTime, FApexNetSample& Out) const
{
	const FTrack* Tr = Tracks.Find(Slot);
	if (!Tr || Tr->Snaps.Num() == 0) return false;
	const double Off = FMath::Min(Tr->OffMin, Tr->OffPrev);
	// 画“现在”的位置（新记录没到就按速度外推）：插值延迟会让傀儡落后，高速时差几米，撞车对不上
	const double Rs = AtTime - RenderDelay - Off;   // 换到发送方时钟
	const TArray<TPair<double, FApexNetCarState>>& Sn = Tr->Snaps;
	auto RotOf = [](const FApexNetCarState& S) { return FRotationMatrix::MakeFromXZ(S.Fwd, S.Up).ToQuat(); };
	const FApexNetCarState& Last = Sn.Last().Value;
	Out.Latest = Last;
	Out.Age = float(AtTime - (Sn.Last().Key + Off));
	Out.bTeleported = Tr->Teleport >= 0.0 && Rs - Tr->Teleport < 0.3 && Rs - Tr->Teleport > -1.0;
	if (Rs >= Sn.Last().Key)
	{
		// 外推：沿圆弧走（速度方向按横摆角速度转一半再乘时间），过弯时比直线外推准得多
		const float Dt = float(FMath::Min(Rs - Sn.Last().Key, 0.25));
		const FQuat Turn(Last.Up, Last.YawRate * Dt);
		const FQuat Half(Last.Up, Last.YawRate * Dt * 0.5f);
		Out.Pos = Last.Pos + Half.RotateVector(Last.Vel) * Dt;
		Out.Rot = Turn * RotOf(Last);
		Out.Vel = Turn.RotateVector(Last.Vel);
	}
	else if (Rs <= Sn[0].Key)
	{
		Out.Pos = Sn[0].Value.Pos;
		Out.Rot = RotOf(Sn[0].Value);
		Out.Vel = Sn[0].Value.Vel;
	}
	else
	{
		int32 i = Sn.Num() - 2;
		while (i > 0 && Sn[i].Key > Rs) --i;
		const FApexNetCarState& A = Sn[i].Value;
		const FApexNetCarState& B = Sn[i + 1].Value;
		const double Span = FMath::Max(1e-4, Sn[i + 1].Key - Sn[i].Key);
		const float K = float(FMath::Clamp((Rs - Sn[i].Key) / Span, 0.0, 1.0));
		// 位置用 Hermite（两端带速度），高速过弯不走直线弦
		const float Sp = float(Span);
		const float K2 = K * K, K3 = K2 * K;
		Out.Pos = A.Pos * (2 * K3 - 3 * K2 + 1) + A.Vel * Sp * (K3 - 2 * K2 + K) + B.Pos * (-2 * K3 + 3 * K2) + B.Vel * Sp * (K3 - K2);
		Out.Rot = FQuat::Slerp(RotOf(A), RotOf(B), K);
		Out.Vel = FMath::Lerp(A.Vel, B.Vel, K);
	}
	return Out.Age < 3.0f;
}

// =========================================================================
// 日志
// =========================================================================

void UApexNetSession::LogLine(const FString& S)
{
	if (!bLog) return;
	LogLines.Add(FString::Printf(TEXT("%.3f %s"), Now() - GClockBase, *S));
	UE_LOG(LogTemp, Display, TEXT("[ApexNet] %s"), *S);
}

void UApexNetSession::FlushLog()
{
	LogFlushT = Now();
	if (!bLog || LogLines.Num() == 0) return;
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("Bench");
	IFileManager::Get().MakeDirectory(*Dir, true);
	const FString Path = Dir / FString::Printf(TEXT("net_%u.txt"), FPlatformProcess::GetCurrentProcessId());
	FString Text = FString::Join(LogLines, TEXT("\n")) + TEXT("\n");
	FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM, &IFileManager::Get(), FILEWRITE_Append);
	LogLines.Reset();
}
