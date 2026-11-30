// Apple MetalFX 时域超分接入（Mac，Apple 芯片）。
//
// 和 ApexDLSS 同一套框架：视图扩展在 BeginRenderViewFamily 里给主视图挂上 FUpscaler（UE 5.9 公开的第三方时域超分
// 接口 ITemporalUpscaler），引擎在 TSR 的位置调用它的 AddPasses。渲染分辨率仍由屏幕百分比 / 动态分辨率决定。
//
// AddPasses 只加一个 RDG 计算 pass；真正的活在 RHI 线程（EnqueueLambda）里，直接编进 UE 自己当前的 Metal 命令缓冲：
//   先结束 UE 当前的编码器（和 UE 自己切换编码器的做法一样），然后
//   ① 自己的计算核（运行时编译的 MSL，见 GInputsSource）把 UE 的速度缓冲 + 深度整理成像素运动向量和 R32F 深度，
//      算法和 ApexDLSS 的 ApexDLSSInputs.usf 一样（静止处用上一帧的视图矩阵算镜头运动）；
//   ② MetalFX 时域超分写输出。
// 不用 UE 的全局着色器，所以加了这个插件不用为 Mac 重新烘焙内容。UE 的贴图是硬件跟踪依赖的（Tracked），同一个命令缓冲里
// 编码器之间的读写顺序由 Metal 保证。
//
// 约定（和 DLSS 一样，Apple 文档：物体往右下移动 10 像素，运动向量是 (-10,-10)）：运动向量 = 上一帧位置 − 当前位置，
// 渲染分辨率的像素单位，y 朝下；抖动 = UE 的 TemporalJitterPixels（采样点相对像素中心的偏移，像素单位）。
// 万一方向不对：命令行 -ApexMetalFXJitterX=-1 / -ApexMetalFXJitterY=-1 翻转。
//
// 保险：本次启动第一次用 MetalFX 前写 Saved/ApexMetalFX.guard，跑满 300 帧（或正常退出）删掉。下次启动发现它还在，说明上次
// 用 MetalFX 时崩了：记到 ApexMetalFX.crashed（带构建日期），这个构建以后都只用 TSR；换了新构建会再试。
// 命令行 -ApexNoMetalFX 完全不用。游戏代码只通过控制台变量和它打交道（r.ApexMetalFX.*）。

#include "Modules/ModuleManager.h"
#include "Misc/CoreDelegates.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "Misc/CommandLine.h"
#include "HAL/IConsoleManager.h"

#if APEX_WITH_METALFX
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeLock.h"
#include "HAL/FileManager.h"
#include "SceneViewExtension.h"
#include "SceneView.h"
#include "TemporalUpscaler.h"
#include "ScreenPass.h"
#include "SystemTextures.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "ShaderParameterStruct.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "IMetalDynamicRHI.h"
#include "MetalRHIContext.h"
#include "MetalCommandBuffer.h"
#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#include <atomic>
#endif

DEFINE_LOG_CATEGORY_STATIC(LogApexMetalFX, Log, All);

static TAutoConsoleVariable<int32> CVarApexMetalFXEnable(
	TEXT("r.ApexMetalFX.Enable"), 0,
	TEXT("1 = 用 Apple MetalFX 时域超分代替 TSR（Mac，Apple 芯片）。由游戏设置写入。"),
	ECVF_RenderThreadSafe);

static TAutoConsoleVariable<float> CVarApexMetalFXJitterScaleX(
	TEXT("r.ApexMetalFX.JitterScaleX"), 1.0f, TEXT("调试用：抖动偏移 X 的倍率（-1 反向）。"), ECVF_RenderThreadSafe);
static TAutoConsoleVariable<float> CVarApexMetalFXJitterScaleY(
	TEXT("r.ApexMetalFX.JitterScaleY"), 1.0f, TEXT("调试用：抖动偏移 Y 的倍率（-1 反向）。"), ECVF_RenderThreadSafe);

static TAutoConsoleVariable<int32> CVarApexMetalFXAvailable(
	TEXT("r.ApexMetalFX.Available"), -1,
	TEXT("只读信息：1 = MetalFX 可用，0 = 不可用（不是 Metal / 系统太旧 / 上次用它时崩了），-1 = 还没初始化。"),
	ECVF_Default);

static TAutoConsoleVariable<float> CVarApexMetalFXMinFraction(
	TEXT("r.ApexMetalFX.MinFraction"), 0.5f,
	TEXT("只读信息：MetalFX 支持的最低渲染比例（= 1 / 最大放大倍数）。"),
	ECVF_Default);

#if APEX_WITH_METALFX

namespace ApexMetalFX
{
	static std::atomic<bool> GAvailable{ false };
	static std::atomic<bool> GBroken{ false };
	static id<MTLDevice> GDevice = nil;                   // RHI 的设备，不归我们释放
	static id<MTLComputePipelineState> GInputsPSO = nil;
	static float GMinScale = 1.0f;                        // MetalFX 支持的放大倍数范围（输出 / 输入）
	static float GMaxScale = 2.0f;
	static const TCHAR* const GDebugName = TEXT("ApexMetalFX");

	// ---------------------------------------------------------------- 崩溃保险
	static FString GuardPath() { return FPaths::ProjectSavedDir() / TEXT("ApexMetalFX.guard"); }
	static FString CrashedPath() { return FPaths::ProjectSavedDir() / TEXT("ApexMetalFX.crashed"); }
	static FString BuildTag() { return FString::Printf(TEXT("%s %s"), *FApp::GetBuildDate(), FApp::GetBuildVersion()); }
	static std::atomic<bool> GGuardWritten{ false };
	static std::atomic<int32> GGoodFrames{ 0 };

	static void ClearGuard()
	{
		if (GGuardWritten.exchange(false))
		{
			IFileManager::Get().Delete(*GuardPath(), false, true, true);
		}
	}

	// ---------------------------------------------------------------- 运动向量 / 深度整理（MSL，运行时编译）
	// UE 的 FMatrix44f 是行主序、行向量（HLSL mul(v, M)）。按行拷成 16 个 float 进 MSL 的 float4x4（列主序）后，
	// MSL 的列 = UE 的行，于是 M * v 就等于 HLSL 的 mul(v, M)。
	struct FInputsParams
	{
		float ClipToPrevClip[16];
		int32 ViewMin[2];
		int32 ViewSize[2];
		float InvViewSize[2];
		uint32 UseVelocity;
		uint32 Pad;
	};
	static_assert(sizeof(FInputsParams) == 96, "要和 MSL 里的 FParams 一样大");

	static const char* const GInputsSource = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct FParams
{
	float4x4 ClipToPrevClip;
	int2 ViewMin;
	int2 ViewSize;
	float2 InvViewSize;
	uint UseVelocity;
	uint Pad;
};

// UE 的速度缓冲：只有动的物体写了（x>0），SM5 下是 gamma 编码（Common.ush 的 DecodeVelocityFromTexture）。
// 没写的地方用深度 + 上一帧的视图矩阵算镜头运动（和 TSR、ApexDLSSInputs.usf 一样）。
// 输出：运动向量 = 上一帧 − 当前，渲染分辨率像素，y 朝下；深度原样（反向 Z）。都从 (0,0) 写起。
kernel void ApexMetalFXInputs(
	depth2d<float, access::read> SceneDepth [[texture(0)]],
	texture2d<float, access::read> SceneVelocity [[texture(1)]],
	texture2d<float, access::write> OutMotion [[texture(2)]],
	texture2d<float, access::write> OutDepth [[texture(3)]],
	constant FParams& P [[buffer(0)]],
	uint2 Gid [[thread_position_in_grid]])
{
	if (Gid.x >= uint(P.ViewSize.x) || Gid.y >= uint(P.ViewSize.y))
	{
		return;
	}
	const uint2 Pos = uint2(P.ViewMin) + Gid;
	const float DeviceZ = SceneDepth.read(Pos);

	float2 ScreenVelocity;
	float4 E = float4(0.0);
	if (P.UseVelocity != 0)
	{
		E = SceneVelocity.read(Pos);
	}
	if (E.x > 0.0)
	{
		const float InvDiv = 1.0 / (0.499 * 0.5);
		const float2 V = E.xy * InvDiv - 32767.0 / 65535.0 * InvDiv;
		ScreenVelocity = (V * abs(V)) * 0.5;
	}
	else
	{
		const float2 ScreenPos = (float2(Gid) + 0.5) * P.InvViewSize * float2(2.0, -2.0) + float2(-1.0, 1.0);
		const float4 PrevClip = P.ClipToPrevClip * float4(ScreenPos, DeviceZ, 1.0);
		ScreenVelocity = ScreenPos - PrevClip.xy / PrevClip.w;
	}
	// 屏幕空间（y 朝上，-1..1）的“当前 − 上一帧”换成像素空间（y 朝下）的“上一帧 − 当前”
	OutMotion.write(float4(ScreenVelocity * float2(-0.5, 0.5) * float2(P.ViewSize), 0.0, 0.0), Gid);
	OutDepth.write(float4(DeviceZ, 0.0, 0.0, 0.0), Gid);
}
)MSL";

	static FString NSErrorText(NSError* Error)
	{
		return Error ? FString(UTF8_TO_TCHAR([[Error localizedDescription] UTF8String])) : FString(TEXT("?"));
	}

	static bool BuildInputsPipeline()
	{
		@autoreleasepool
		{
			NSError* Error = nil;
			MTLCompileOptions* Options = [[MTLCompileOptions alloc] init];
			id<MTLLibrary> Library = [GDevice newLibraryWithSource:[NSString stringWithUTF8String:GInputsSource] options:Options error:&Error];
			[Options release];
			if (!Library)
			{
				UE_LOG(LogApexMetalFX, Error, TEXT("编译 MetalFX 输入整理核失败：%s"), *NSErrorText(Error));
				return false;
			}
			id<MTLFunction> Function = [Library newFunctionWithName:@"ApexMetalFXInputs"];
			[Library release];
			if (!Function)
			{
				return false;
			}
			GInputsPSO = [GDevice newComputePipelineStateWithFunction:Function error:&Error];
			[Function release];
			if (!GInputsPSO)
			{
				UE_LOG(LogApexMetalFX, Error, TEXT("创建 MetalFX 输入整理管线失败：%s"), *NSErrorText(Error));
				return false;
			}
		}
		return true;
	}

	// ---------------------------------------------------------------- 释放：GPU 用完前不能放，排队过几帧再放
	struct FDeferredRelease { id Object; uint64 Frame; };
	static FCriticalSection GDeferredLock;
	static TArray<FDeferredRelease> GDeferred;
	static std::atomic<uint64> GLastRenderFrame{ 0 };

	static void DeferRelease(id Object)
	{
		if (Object)
		{
			FScopeLock Lock(&GDeferredLock);
			GDeferred.Add({ Object, GLastRenderFrame.load() });
		}
	}

	static void ProcessDeferred(uint64 CurrentFrame, bool bAll)
	{
		TArray<id> ToRelease;
		{
			FScopeLock Lock(&GDeferredLock);
			for (int32 i = GDeferred.Num() - 1; i >= 0; --i)
			{
				if (bAll || CurrentFrame >= GDeferred[i].Frame + 5)
				{
					ToRelease.Add(GDeferred[i].Object);
					GDeferred.RemoveAtSwap(i);
				}
			}
		}
		for (id Object : ToRelease)
		{
			[Object release];
		}
	}

	static bool HasDeferred()
	{
		FScopeLock Lock(&GDeferredLock);
		return GDeferred.Num() > 0;
	}

	// ---------------------------------------------------------------- 拿 UE 当前的 Metal 编码器（受保护成员，用成员指针取）
	struct FContextAccess : public FMetalRHICommandContext
	{
		static FMetalCommandEncoder FMetalRHICommandContext::* Encoder() { return &FContextAccess::CurrentEncoder; }
		static TRefCountPtr<FMetalFence> FMetalRHICommandContext::* EncoderFence() { return &FContextAccess::CurrentEncoderFence; }
	};

	/** 每帧交给 RHI 线程的参数 */
	struct FEvalArgs
	{
		FIntPoint InSize = FIntPoint::ZeroValue;
		FIntPoint OutSize = FIntPoint::ZeroValue;
		FIntPoint Extent = FIntPoint::ZeroValue;
		FVector2f Jitter = FVector2f::ZeroVector;
		float PreExposure = 1.0f;
		bool bReset = false;
		uint64 Frame = 0;
		FInputsParams Params;
	};

	/** MetalFX 的历史在 scaler 自己里面；挂在视图状态上，视图销毁时一起释放 */
	class FHistory final : public UE::Renderer::Private::ITemporalUpscaler::IHistory
	{
	public:
		// RHI 线程
		id<MTLFXTemporalScaler> Scaler = nil;
		FIntPoint ScalerIn = FIntPoint::ZeroValue;
		FIntPoint ScalerOut = FIntPoint::ZeroValue;
		MTLPixelFormat ScalerColorFormat = MTLPixelFormatInvalid;
		MTLPixelFormat ScalerOutFormat = MTLPixelFormatInvalid;
		bool bSceneDepthDirect = false;      // R32F 深度副本不被接受时，直接给 UE 的深度贴图

		// 渲染线程：上一帧的视图矩阵（算镜头运动用）
		FViewMatrices PrevMatrices;
		bool bHasPrevMatrices = false;

		virtual ~FHistory() override
		{
			DeferRelease(Scaler);
		}

		virtual const TCHAR* GetDebugName() const override { return GDebugName; }
		virtual uint64 GetGPUSizeBytes() const override { return 0; }

		virtual void AddRef() const override { Refs.fetch_add(1); }
		virtual FReturnedRefCountValue Release() const override
		{
			const uint32 Left = Refs.fetch_sub(1) - 1;
			if (Left == 0)
			{
				delete this;
			}
			return FReturnedRefCountValue(Left);
		}
		virtual FReturnedRefCountValue GetRefCount() const override { return FReturnedRefCountValue(Refs.load()); }

	private:
		mutable std::atomic<uint32> Refs{ 0 };
	};

	/** 渲染线程：视图状态 → 它最近用的历史。引擎在开局 / 复位等镜头切换时会丢掉历史；scaler 按视图留着，只让它 reset */
	struct FCachedHistory { TRefCountPtr<FHistory> History; uint64 LastFrame = 0; };
	static FCriticalSection GCacheLock;
	static TMap<const void*, FCachedHistory> GHistoryCache;

	static TRefCountPtr<FHistory> FindCachedHistory(const void* ViewState)
	{
		FScopeLock Lock(&GCacheLock);
		const FCachedHistory* Found = ViewState ? GHistoryCache.Find(ViewState) : nullptr;
		return Found ? Found->History : TRefCountPtr<FHistory>();
	}

	static void CacheHistory(const void* ViewState, const TRefCountPtr<FHistory>& History)
	{
		if (!ViewState)
		{
			return;
		}
		const uint64 Frame = GFrameCounterRenderThread;
		FScopeLock Lock(&GCacheLock);
		FCachedHistory& Entry = GHistoryCache.FindOrAdd(ViewState);
		Entry.History = History;
		Entry.LastFrame = Frame;
		for (auto It = GHistoryCache.CreateIterator(); It; ++It)
		{
			if (Frame > It.Value().LastFrame + 7200)
			{
				It.RemoveCurrent();
			}
		}
	}

	static void ClearHistoryCache()
	{
		FScopeLock Lock(&GCacheLock);
		GHistoryCache.Empty();
	}

	static bool HasUsage(id<MTLTexture> Texture, MTLTextureUsage Needed)
	{
		return (Texture.usage & Needed) == Needed;
	}

	static void EvaluateOnRHI(FRHICommandListBase& ExecutingCmdList, FHistory& History, const FEvalArgs& Args,
		id<MTLTexture> Color, id<MTLTexture> SceneDepth, id<MTLTexture> Velocity, id<MTLTexture> Motion, id<MTLTexture> Depth, id<MTLTexture> Output)
	{
		ProcessDeferred(Args.Frame, false);
		if (GBroken || !Color || !SceneDepth || !Velocity || !Motion || !Depth || !Output)
		{
			return;
		}

		// MetalFX 输入的最大尺寸取贴图实际大小（不超过输出），输出尺寸 / 格式变了才重建
		const FIntPoint MaxIn(FMath::Min(Args.Extent.X, Args.OutSize.X), FMath::Min(Args.Extent.Y, Args.OutSize.Y));
		bool bReset = Args.bReset;
		if (!History.Scaler || History.ScalerIn != MaxIn || History.ScalerOut != Args.OutSize
			|| History.ScalerColorFormat != Color.pixelFormat || History.ScalerOutFormat != Output.pixelFormat)
		{
			DeferRelease(History.Scaler);
			History.Scaler = nil;

			auto TryCreate = [&](MTLPixelFormat DepthFormat) -> id<MTLFXTemporalScaler>
			{
				MTLFXTemporalScalerDescriptor* Desc = [[MTLFXTemporalScalerDescriptor alloc] init];
				Desc.colorTextureFormat = Color.pixelFormat;
				Desc.depthTextureFormat = DepthFormat;
				Desc.motionTextureFormat = Motion.pixelFormat;
				Desc.outputTextureFormat = Output.pixelFormat;
				Desc.inputWidth = static_cast<NSUInteger>(MaxIn.X);
				Desc.inputHeight = static_cast<NSUInteger>(MaxIn.Y);
				Desc.outputWidth = static_cast<NSUInteger>(Args.OutSize.X);
				Desc.outputHeight = static_cast<NSUInteger>(Args.OutSize.Y);
				Desc.autoExposureEnabled = YES;
				Desc.inputContentPropertiesEnabled = YES;
				Desc.inputContentMinScale = GMinScale;
				Desc.inputContentMaxScale = GMaxScale;
				id<MTLFXTemporalScaler> Created = [Desc newTemporalScalerWithDevice:GDevice];
				[Desc release];
				return Created;
			};
			History.bSceneDepthDirect = false;
			History.Scaler = TryCreate(Depth.pixelFormat);
			if (!History.Scaler)
			{
				History.bSceneDepthDirect = true;
				History.Scaler = TryCreate(SceneDepth.pixelFormat);
			}
			if (!History.Scaler)
			{
				UE_LOG(LogApexMetalFX, Error, TEXT("创建 MetalFX 失败（输入最大 %dx%d → 输出 %dx%d，颜色格式 %d，深度 %d，运动 %d，输出 %d），改回 TSR"),
					MaxIn.X, MaxIn.Y, Args.OutSize.X, Args.OutSize.Y, static_cast<int32>(Color.pixelFormat), static_cast<int32>(Depth.pixelFormat),
					static_cast<int32>(Motion.pixelFormat), static_cast<int32>(Output.pixelFormat));
				GBroken = true;
				return;
			}
			History.Scaler.depthReversed = YES;   // UE 用反向 Z
			History.Scaler.motionVectorScaleX = 1.0f;
			History.Scaler.motionVectorScaleY = 1.0f;
			History.ScalerIn = MaxIn;
			History.ScalerOut = Args.OutSize;
			History.ScalerColorFormat = Color.pixelFormat;
			History.ScalerOutFormat = Output.pixelFormat;

			// 贴图用途不够 MetalFX 会直接断言（整个游戏崩），先查
			const bool bUsageOk = HasUsage(Color, History.Scaler.colorTextureUsage) && HasUsage(History.bSceneDepthDirect ? SceneDepth : Depth, History.Scaler.depthTextureUsage)
				&& HasUsage(Motion, History.Scaler.motionTextureUsage) && HasUsage(Output, History.Scaler.outputTextureUsage);
			UE_LOG(LogApexMetalFX, Log, TEXT("MetalFX 已创建：输入最大 %dx%d → 输出 %dx%d，放大 %.2f–%.2f 倍，深度用%s，贴图用途%s"),
				MaxIn.X, MaxIn.Y, Args.OutSize.X, Args.OutSize.Y, GMinScale, GMaxScale, History.bSceneDepthDirect ? TEXT("场景深度") : TEXT("R32F 副本"),
				bUsageOk ? TEXT("满足") : TEXT("不满足，改回 TSR"));
			if (!bUsageOk)
			{
				GBroken = true;
				return;
			}
			bReset = true;
		}

		const float Scale = static_cast<float>(Args.OutSize.X) / static_cast<float>(FMath::Max(1, Args.InSize.X));
		if (Args.InSize.X > MaxIn.X || Args.InSize.Y > MaxIn.Y || Scale < GMinScale - 0.01f || Scale > GMaxScale + 0.01f)
		{
			// 引擎按 GetMin/MaxUpsampleResolutionFraction 限过渲染比例，正常到不了这里
			UE_LOG(LogApexMetalFX, Warning, TEXT("渲染尺寸 %dx%d 超出 MetalFX 支持范围（输出 %dx%d），改回 TSR"), Args.InSize.X, Args.InSize.Y, Args.OutSize.X, Args.OutSize.Y);
			GBroken = true;
			return;
		}

		FMetalRHICommandContext& Context = FMetalRHICommandContext::Get(ExecutingCmdList);
		if (Context.IsInsideRenderPass())
		{
			UE_LOG(LogApexMetalFX, Error, TEXT("MetalFX 被放在了渲染通道里，改回 TSR"));
			GBroken = true;
			return;
		}

		@autoreleasepool
		{
			// 结束 UE 当前的编码器（和 UE 切换编码器时一样：记下它的栅栏、清掉绑定缓存），然后往同一个命令缓冲里编自己的
			FMetalCommandEncoder& Encoder = Context.*FContextAccess::Encoder();
			id<MTLCommandBuffer> CommandBuffer = (id<MTLCommandBuffer>)Context.GetCurrentCommandBuffer()->GetMTLCmdBuffer();
			if (Encoder.IsAnyCommandEncoderActive())
			{
				Context.*FContextAccess::EncoderFence() = Encoder.EndEncoding();
				Context.GetStateCache().ResetBindings();
			}

			// ① 运动向量 + 深度
			id<MTLComputeCommandEncoder> Compute = [CommandBuffer computeCommandEncoder];
			[Compute setComputePipelineState:GInputsPSO];
			[Compute setTexture:SceneDepth atIndex:0];
			[Compute setTexture:Velocity atIndex:1];
			[Compute setTexture:Motion atIndex:2];
			[Compute setTexture:Depth atIndex:3];
			[Compute setBytes:&Args.Params length:sizeof(FInputsParams) atIndex:0];
			const NSUInteger GroupsX = (static_cast<NSUInteger>(Args.InSize.X) + 7) / 8;
			const NSUInteger GroupsY = (static_cast<NSUInteger>(Args.InSize.Y) + 7) / 8;
			[Compute dispatchThreadgroups:MTLSizeMake(GroupsX, GroupsY, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
			[Compute endEncoding];

			// ② MetalFX
			id<MTLFXTemporalScaler> Scaler = History.Scaler;
			Scaler.colorTexture = Color;
			Scaler.depthTexture = History.bSceneDepthDirect ? SceneDepth : Depth;
			Scaler.motionTexture = Motion;
			Scaler.outputTexture = Output;
			Scaler.inputContentWidth = static_cast<NSUInteger>(Args.InSize.X);
			Scaler.inputContentHeight = static_cast<NSUInteger>(Args.InSize.Y);
			Scaler.jitterOffsetX = Args.Jitter.X;
			Scaler.jitterOffsetY = Args.Jitter.Y;
			Scaler.preExposure = Args.PreExposure;
			Scaler.reset = bReset ? YES : NO;
			[Scaler encodeToCommandBuffer:CommandBuffer];
		}

		// 平安跑满 300 帧就删掉崩溃保险
		if (GGuardWritten && GGoodFrames.fetch_add(1) + 1 >= 300)
		{
			ClearGuard();
		}
	}

	BEGIN_SHADER_PARAMETER_STRUCT(FMetalFXPassParameters, )
		RDG_TEXTURE_ACCESS(Color, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(SceneDepth, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(Velocity, ERHIAccess::SRVCompute)
		RDG_TEXTURE_ACCESS(Motion, ERHIAccess::UAVCompute)
		RDG_TEXTURE_ACCESS(Depth, ERHIAccess::UAVCompute)
		RDG_TEXTURE_ACCESS(Output, ERHIAccess::UAVCompute)
	END_SHADER_PARAMETER_STRUCT()

	class FUpscaler final : public UE::Renderer::Private::ITemporalUpscaler
	{
	public:
		virtual const TCHAR* GetDebugName() const override { return GDebugName; }
		virtual float GetMinUpsampleResolutionFraction() const override { return 1.0f / GMaxScale; }
		virtual float GetMaxUpsampleResolutionFraction() const override { return FMath::Min(1.0f, 1.0f / GMinScale); }
		virtual ITemporalUpscaler* Fork_GameThread(const FSceneViewFamily& ViewFamily) const override { return new FUpscaler(); }

		virtual FOutputs AddPasses(FRDGBuilder& GraphBuilder, const FSceneView& View, const FInputs& Inputs) const override
		{
			const FIntRect InRect = Inputs.SceneColor.ViewRect;
			const FIntRect DepthRect = Inputs.SceneDepth.ViewRect;
			const FIntPoint OutSize = Inputs.OutputViewRect.Size();
			const FIntPoint Extent = Inputs.SceneDepth.Texture->Desc.Extent;

			// 第一次真正用 MetalFX：写崩溃保险
			if (!GGuardWritten.exchange(true))
			{
				GGoodFrames = 0;
				FFileHelper::SaveStringToFile(BuildTag(), *GuardPath());
			}

			FRDGTextureRef Motion = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(Extent, PF_G16R16F, FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("ApexMetalFX.MotionVectors"));
			FRDGTextureRef Depth = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(Extent, PF_R32_FLOAT, FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV),
				TEXT("ApexMetalFX.Depth"));
			FRDGTextureRef Output = GraphBuilder.CreateTexture(
				FRDGTextureDesc::Create2D(OutSize, PF_FloatRGBA, FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV | TexCreate_RenderTargetable),
				TEXT("ApexMetalFX.Output"));
			const bool bHasVelocity = Inputs.SceneVelocity.Texture != nullptr;
			FRDGTextureRef Velocity = bHasVelocity ? Inputs.SceneVelocity.Texture : GSystemTextures.GetBlackDummy(GraphBuilder);

			TRefCountPtr<FHistory> History;
			if (Inputs.PrevHistory.IsValid())
			{
				// 引擎保证 PrevHistory 的名字和 GetDebugName() 是同一个指针，所以一定是我们的类型
				History = static_cast<FHistory*>(Inputs.PrevHistory.GetReference());
			}
			else
			{
				History = FindCachedHistory(View.State);
				if (!History.IsValid())
				{
					History = new FHistory();
				}
			}
			CacheHistory(View.State, History);

			FEvalArgs Args;
			Args.InSize = InRect.Size();
			Args.OutSize = OutSize;
			Args.Extent = Extent;
			Args.Jitter = FVector2f(Inputs.TemporalJitterPixels.X * CVarApexMetalFXJitterScaleX.GetValueOnRenderThread(),
				Inputs.TemporalJitterPixels.Y * CVarApexMetalFXJitterScaleY.GetValueOnRenderThread());
			Args.PreExposure = Inputs.PreExposure;
			Args.bReset = !Inputs.PrevHistory.IsValid() || View.bCameraCut;
			Args.Frame = GFrameCounterRenderThread;
			GLastRenderFrame = GFrameCounterRenderThread;

			// 镜头运动：和引擎算 View.ClipToPrevClip 一样（SceneView.cpp），上一帧矩阵自己记
			{
				const FViewMatrices& Cur = View.ViewMatrices;
				const FViewMatrices& Prev = (History->bHasPrevMatrices && !Args.bReset) ? History->PrevMatrices : Cur;
				const FVector DeltaTranslation = Prev.GetPreViewTranslation() - Cur.GetPreViewTranslation();
				const FMatrix InvViewProj = Cur.ComputeInvProjectionNoAAMatrix() * Cur.GetTranslatedViewMatrix().GetTransposed();
				const FMatrix PrevViewProj = FTranslationMatrix(DeltaTranslation) * Prev.GetTranslatedViewMatrix() * Prev.ComputeProjectionNoAAMatrix();
				const FMatrix44f ClipToPrevClip(InvViewProj * PrevViewProj);
				for (int32 Row = 0; Row < 4; ++Row)
				{
					for (int32 Col = 0; Col < 4; ++Col)
					{
						Args.Params.ClipToPrevClip[Row * 4 + Col] = ClipToPrevClip.M[Row][Col];
					}
				}
				History->PrevMatrices = Cur;
				History->bHasPrevMatrices = true;
			}
			Args.Params.ViewMin[0] = DepthRect.Min.X;
			Args.Params.ViewMin[1] = DepthRect.Min.Y;
			Args.Params.ViewSize[0] = InRect.Width();
			Args.Params.ViewSize[1] = InRect.Height();
			Args.Params.InvViewSize[0] = 1.0f / static_cast<float>(FMath::Max(1, InRect.Width()));
			Args.Params.InvViewSize[1] = 1.0f / static_cast<float>(FMath::Max(1, InRect.Height()));
			Args.Params.UseVelocity = bHasVelocity ? 1u : 0u;
			Args.Params.Pad = 0u;

			FMetalFXPassParameters* PassParameters = GraphBuilder.AllocParameters<FMetalFXPassParameters>();
			PassParameters->Color = Inputs.SceneColor.Texture;
			PassParameters->SceneDepth = Inputs.SceneDepth.Texture;
			PassParameters->Velocity = Velocity;
			PassParameters->Motion = Motion;
			PassParameters->Depth = Depth;
			PassParameters->Output = Output;

			GraphBuilder.AddPass(
				RDG_EVENT_NAME("MetalFX %dx%d -> %dx%d", InRect.Width(), InRect.Height(), OutSize.X, OutSize.Y),
				PassParameters,
				ERDGPassFlags::Compute | ERDGPassFlags::NeverCull,
				[PassParameters, Args, History](FRHICommandListImmediate& RHICmdList)
				{
					FRHITexture* ColorRHI = PassParameters->Color->GetRHI();
					FRHITexture* SceneDepthRHI = PassParameters->SceneDepth->GetRHI();
					FRHITexture* VelocityRHI = PassParameters->Velocity->GetRHI();
					FRHITexture* MotionRHI = PassParameters->Motion->GetRHI();
					FRHITexture* DepthRHI = PassParameters->Depth->GetRHI();
					FRHITexture* OutputRHI = PassParameters->Output->GetRHI();
					RHICmdList.EnqueueLambda(TEXT("ApexMetalFX"),
						[ColorRHI, SceneDepthRHI, VelocityRHI, MotionRHI, DepthRHI, OutputRHI, Args, History](FRHICommandListBase& ExecutingCmdList)
						{
							EvaluateOnRHI(ExecutingCmdList, *History, Args,
								(id<MTLTexture>)ColorRHI->GetNativeResource(), (id<MTLTexture>)SceneDepthRHI->GetNativeResource(),
								(id<MTLTexture>)VelocityRHI->GetNativeResource(), (id<MTLTexture>)MotionRHI->GetNativeResource(),
								(id<MTLTexture>)DepthRHI->GetNativeResource(), (id<MTLTexture>)OutputRHI->GetNativeResource());
						});
				});

			FOutputs Outputs;
			Outputs.FullRes = FScreenPassTexture(Output, Inputs.OutputViewRect);
			Outputs.NewHistory = History.GetReference();
			return Outputs;
		}
	};

	class FViewExtension final : public FSceneViewExtensionBase
	{
	public:
		FViewExtension(const FAutoRegister& AutoRegister) : FSceneViewExtensionBase(AutoRegister) {}

		virtual void SetupViewFamily(FSceneViewFamily& InViewFamily) override {}
		virtual void SetupView(FSceneViewFamily& InViewFamily, FSceneView& InView) override {}

		virtual void BeginRenderViewFamily(FSceneViewFamily& InViewFamily) override
		{
			const bool bWant = GAvailable && !GBroken && CVarApexMetalFXEnable.GetValueOnGameThread() != 0;
			if (!bWant)
			{
				// 关掉以后，缓存和排队的旧 scaler 也要放掉（占显存）
				if (HasDeferred() || bCacheMayHold)
				{
					bCacheMayHold = false;
					ENQUEUE_RENDER_COMMAND(ApexMetalFXRelease)([](FRHICommandListImmediate& RHICmdList)
					{
						ClearHistoryCache();
						const uint64 Frame = GFrameCounterRenderThread;
						GLastRenderFrame = Frame;
						RHICmdList.EnqueueLambda(TEXT("ApexMetalFXRelease"), [Frame](FRHICommandListBase&) { ProcessDeferred(Frame, false); });
					});
				}
				return;
			}
			if (!InViewFamily.bIsMainViewFamily || InViewFamily.GetTemporalUpscalerInterface() || !InViewFamily.EngineShowFlags.PostProcessing)
			{
				return;
			}
			for (const FSceneView* View : InViewFamily.Views)
			{
				// MetalFX 从贴图 (0,0) 读，只接左上角对齐的单个主视图
				if (!View || !View->State || View->bIsSceneCapture || View->bIsReflectionCapture || View->bIsPlanarReflection
					|| View->PrimaryScreenPercentageMethod != EPrimaryScreenPercentageMethod::TemporalUpscale
					|| View->UnscaledViewRect.Min != FIntPoint::ZeroValue)
				{
					return;
				}
			}
			if (InViewFamily.Views.Num() != 1)
			{
				return;
			}
			InViewFamily.SetTemporalUpscalerInterface(new FUpscaler());
			bCacheMayHold = true;
		}

	private:
		bool bCacheMayHold = false; // 游戏线程
	};

	static TSharedPtr<FViewExtension, ESPMode::ThreadSafe> GViewExtension;

	static void Init()
	{
		if (!GDynamicRHI || RHIGetInterfaceType() != ERHIInterfaceType::Metal)
		{
			UE_LOG(LogApexMetalFX, Log, TEXT("MetalFX 不可用：不是 Metal 渲染"));
			return;
		}
		if (FParse::Param(FCommandLine::Get(), TEXT("ApexNoMetalFX")))
		{
			UE_LOG(LogApexMetalFX, Log, TEXT("MetalFX 不可用：命令行关闭"));
			return;
		}

		// 崩溃保险
		IFileManager& Files = IFileManager::Get();
		const FString Tag = BuildTag();
		FString Crashed;
		if (FFileHelper::LoadFileToString(Crashed, *CrashedPath()) && Crashed.TrimStartAndEnd() == Tag)
		{
			UE_LOG(LogApexMetalFX, Warning, TEXT("这个版本上次用 MetalFX 时崩过（%s），只用 TSR"), *CrashedPath());
			return;
		}
		if (Files.FileExists(*GuardPath()))
		{
			FString GuardTag;
			FFileHelper::LoadFileToString(GuardTag, *GuardPath());
			Files.Delete(*GuardPath(), false, true, true);
			if (GuardTag.TrimStartAndEnd() == Tag)
			{
				FFileHelper::SaveStringToFile(Tag, *CrashedPath());
				UE_LOG(LogApexMetalFX, Warning, TEXT("上次启动用 MetalFX 后没有正常结束，这个版本以后只用 TSR（删掉 %s 可以再试）"), *CrashedPath());
				return;
			}
		}

		GDevice = (id<MTLDevice>)GetIMetalDynamicRHI()->RHIGetDevice();
		if (!GDevice || ![MTLFXTemporalScalerDescriptor supportsDevice:GDevice])
		{
			UE_LOG(LogApexMetalFX, Log, TEXT("MetalFX 不可用：这块 GPU 不支持时域超分"));
			return;
		}
		if (@available(macOS 14.4, *))
		{
			GMinScale = FMath::Clamp([MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:GDevice], 1.0f, 2.0f);
			GMaxScale = FMath::Clamp([MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:GDevice], GMinScale, 3.0f);
		}
		if (!BuildInputsPipeline())
		{
			return;
		}

		GAvailable = true;
		CVarApexMetalFXMinFraction->Set(1.0f / GMaxScale, ECVF_SetByCode);
		UE_LOG(LogApexMetalFX, Log, TEXT("Apple MetalFX 时域超分可用：%s，放大 %.2f–%.2f 倍"),
			UTF8_TO_TCHAR([[GDevice name] UTF8String]), GMinScale, GMaxScale);
	}

	static void Shutdown()
	{
		ClearHistoryCache();
		ProcessDeferred(0, true);
		if (GInputsPSO)
		{
			[GInputsPSO release];
			GInputsPSO = nil;
		}
		ClearGuard();
	}
}

#endif // APEX_WITH_METALFX

class FApexMetalFXModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
#if APEX_WITH_METALFX
		FCoreDelegates::GetOnPostEngineInit().AddRaw(this, &FApexMetalFXModule::OnPostEngineInit);
		FCoreDelegates::OnEnginePreExit.AddRaw(this, &FApexMetalFXModule::OnEnginePreExit);
#endif
	}

	virtual void ShutdownModule() override
	{
#if APEX_WITH_METALFX
		FCoreDelegates::GetOnPostEngineInit().RemoveAll(this);
		FCoreDelegates::OnEnginePreExit.RemoveAll(this);
#endif
	}

private:
#if APEX_WITH_METALFX
	void OnPostEngineInit()
	{
		using namespace ApexMetalFX;
		if (!IsRunningCommandlet())
		{
			Init();
		}
		CVarApexMetalFXAvailable->Set(GAvailable ? 1 : 0, ECVF_SetByCode);
		float JX = 1.0f, JY = 1.0f;
		if (FParse::Value(FCommandLine::Get(), TEXT("ApexMetalFXJitterX="), JX)) CVarApexMetalFXJitterScaleX->Set(JX, ECVF_SetByCode);
		if (FParse::Value(FCommandLine::Get(), TEXT("ApexMetalFXJitterY="), JY)) CVarApexMetalFXJitterScaleY->Set(JY, ECVF_SetByCode);
		if (GAvailable)
		{
			GViewExtension = FSceneViewExtensions::NewExtension<FViewExtension>();
		}
	}

	void OnEnginePreExit()
	{
		using namespace ApexMetalFX;
		GViewExtension.Reset();
		if (GAvailable)
		{
			FlushRenderingCommands();
			ENQUEUE_RENDER_COMMAND(ApexMetalFXShutdown)([](FRHICommandListImmediate& RHICmdList)
			{
				RHICmdList.SubmitAndBlockUntilGPUIdle();
				Shutdown();
			});
			FlushRenderingCommands();
		}
	}
#endif
};

IMPLEMENT_MODULE(FApexMetalFXModule, ApexMetalFX)
