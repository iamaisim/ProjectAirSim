#include "Tiles/TileHttpServerActor.h"
#include "UnrealCompatibility.h"

#include "Async/Async.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "HAL/PlatformFileManager.h"
#include "HAL/PlatformProcess.h"
#include "HttpPath.h"
#include "HttpServerModule.h"
#include "IHttpRouter.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Tiles/TileCameraActor.h"
#include "Tiles/TileMercatorLibrary.h"

DEFINE_LOG_CATEGORY_STATIC(LogTileHttpServer, Log, All);

ATileHttpServerActor::ATileHttpServerActor() {
  PrimaryActorTick.bCanEverTick = false;

  Port = 8080;
  TileSize = 256;
  MinZoom = 0;
  MaxZoom = 20;
  bStartOnBeginPlay = true;
  bLogRequests = true;
}

void ATileHttpServerActor::BeginPlay() {
  Super::BeginPlay();

  NormalizeZoomSettings();
  // -TilePort=8081 on the command line overrides the port saved in the level,
  // so a ground station that is already set up does not need to change.
  int32 CommandLinePort = 0;
  if (FParse::Value(FCommandLine::Get(), TEXT("TilePort="), CommandLinePort) &&
      CommandLinePort > 0 && CommandLinePort < 65536) {
    Port = CommandLinePort;
  }
  if (bStartOnBeginPlay) {
    StartServer();
  }
}

void ATileHttpServerActor::EndPlay(const EEndPlayReason::Type EndPlayReason) {
  StopServer();
  Super::EndPlay(EndPlayReason);
}

void ATileHttpServerActor::StartServer() {
  if (HttpRouter.IsValid()) {
    return;
  }

  NormalizeZoomSettings();
  FHttpServerModule& HttpServerModule = FHttpServerModule::Get();
  HttpRouter = HttpServerModule.GetHttpRouter(Port);
  if (!HttpRouter.IsValid()) {
    UE_LOG(LogTileHttpServer, Warning,
           TEXT("Failed to get HTTP router on port %d"), Port);
    return;
  }

  const FString Route = FString::Printf(TEXT("%s/:z/:x/:y"), *RoutePrefix);
  TWeakObjectPtr<ATileHttpServerActor> WeakThis(this);
  // UE 5.2 declares FHttpRequestHandler as a TFunction; newer engines use a
  // TDelegate.
#if UE_IS_5_2
  const FHttpRequestHandler Handler = FHttpRequestHandler(
#else
  const FHttpRequestHandler Handler = FHttpRequestHandler::CreateLambda(
#endif
      [WeakThis](const FHttpServerRequest& Request,
                 const FHttpResultCallback& OnComplete) {
        if (!WeakThis.IsValid()) {
          return false;
        }
        return WeakThis->HandleTileRequest(Request, OnComplete);
      });
  RouteHandle =
      HttpRouter->BindRoute(FHttpPath(Route), EHttpServerRequestVerbs::VERB_GET,
                            Handler);

  HttpServerModule.StartAllListeners();
  UE_LOG(LogTileHttpServer, Log,
         TEXT("Tile HTTP server listening on port %d, route %s"), Port, *Route);
}

void ATileHttpServerActor::StopServer() {
  if (!HttpRouter.IsValid()) {
    return;
  }

  if (RouteHandle.IsValid()) {
    HttpRouter->UnbindRoute(RouteHandle);
    RouteHandle.Reset();
  }

  FHttpServerModule::Get().StopAllListeners();
  HttpRouter.Reset();
  UE_LOG(LogTileHttpServer, Log, TEXT("Tile HTTP server stopped"));
}

bool ATileHttpServerActor::HandleTileRequest(const FHttpServerRequest& Request,
                                             const FHttpResultCallback& OnComplete) {
  if (bLogRequests) {
    UE_LOG(LogTileHttpServer, Log, TEXT("Request: %s"),
           *Request.RelativePath.GetPath());
  }

  const FString* ZStr = Request.PathParams.Find(TEXT("z"));
  const FString* XStr = Request.PathParams.Find(TEXT("x"));
  const FString* YStr = Request.PathParams.Find(TEXT("y"));
  if (!ZStr || !XStr || !YStr) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Warning, TEXT("Missing path params for %s"),
             *Request.RelativePath.GetPath());
    }
    OnComplete(FHttpServerResponse::Error(EHttpServerResponseCodes::BadRequest,
                                          TEXT("BadRequest"),
                                          TEXT("Missing path params")));
    return true;
  }

  FString YValue = **YStr;
  if (YValue.EndsWith(TEXT(".png"), ESearchCase::IgnoreCase)) {
    YValue.LeftChopInline(4);
  }

  if (YValue.IsEmpty()) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Warning, TEXT("Invalid Y value for %s"),
             *Request.RelativePath.GetPath());
    }
    OnComplete(FHttpServerResponse::Error(EHttpServerResponseCodes::BadRequest,
                                          TEXT("BadRequest"),
                                          TEXT("Invalid tile y")));
    return true;
  }

  int32 Zoom = 0;
  int32 X = 0;
  int32 Y = 0;
  if (!TryParseTileIndex(*ZStr, Zoom) || !TryParseTileIndex(*XStr, X) ||
      !TryParseTileIndex(YValue, Y)) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Warning, TEXT("Invalid tile path %s"),
             *Request.RelativePath.GetPath());
    }
    OnComplete(FHttpServerResponse::Error(EHttpServerResponseCodes::BadRequest,
                                          TEXT("BadRequest"),
                                          TEXT("Invalid tile index")));
    return true;
  }

  if (Zoom < MinZoom || Zoom > MaxZoom) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Warning,
             TEXT("Zoom out of range: z=%d (min=%d max=%d)"), Zoom, MinZoom,
             MaxZoom);
    }
    OnComplete(FHttpServerResponse::Error(EHttpServerResponseCodes::NotFound,
                                          TEXT("NotFound"),
                                          TEXT("Zoom out of range")));
    return true;
  }

  if (!UTileMercatorLibrary::IsValidTile(Zoom, X, Y)) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Warning,
             TEXT("Tile index out of range: z=%d x=%d y=%d"), Zoom, X, Y);
    }
    OnComplete(FHttpServerResponse::Error(EHttpServerResponseCodes::NotFound,
                                          TEXT("NotFound"),
                                          TEXT("Tile index out of range")));
    return true;
  }

  const FString TilePath = BuildTilePath(Zoom, X, Y);
  const bool bCanRender = bRenderMissingTiles && TileCamera != nullptr;
  TArray<uint8> Data;
  if ((bServeCachedTiles || !bCanRender) && LoadFileToArray(TilePath, Data)) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Log, TEXT("Cache hit: z=%d x=%d y=%d"), Zoom, X,
             Y);
    }
    OnComplete(FHttpServerResponse::Create(MoveTemp(Data), TEXT("image/png")));
    return true;
  }

  if (!bCanRender) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Log,
             TEXT("Cache miss: z=%d x=%d y=%d (render disabled)"), Zoom, X, Y);
    }
    OnComplete(FHttpServerResponse::Error(EHttpServerResponseCodes::NotFound,
                                          TEXT("NotFound"),
                                          TEXT("Tile missing")));
    return true;
  }

  TArray<uint8> Png;
  bool bRendered = false;

  auto RenderOnGameThread = [this, Zoom, X, Y, &Png, &bRendered]() {
    FScopeLock Lock(&RenderMutex);
    bRendered = RenderTileToPng(Zoom, X, Y, Png);
  };

  if (IsInGameThread()) {
    RenderOnGameThread();
  } else {
    FEvent* DoneEvent = FPlatformProcess::GetSynchEventFromPool();
    AsyncTask(ENamedThreads::GameThread, [RenderOnGameThread, DoneEvent]() {
      RenderOnGameThread();
      DoneEvent->Trigger();
    });
    DoneEvent->Wait();
    FPlatformProcess::ReturnSynchEventToPool(DoneEvent);
  }

  if (!bRendered) {
    if (bLogRequests) {
      UE_LOG(LogTileHttpServer, Warning, TEXT("Render failed: z=%d x=%d y=%d"),
             Zoom, X, Y);
    }
    OnComplete(FHttpServerResponse::Error(EHttpServerResponseCodes::NotFound,
                                          TEXT("NotFound"),
                                          TEXT("Tile render failed")));
    return true;
  }

  SaveArrayToFile(TilePath, Png);
  if (bLogRequests) {
    UE_LOG(LogTileHttpServer, Log, TEXT("Rendered: z=%d x=%d y=%d (saved)"),
           Zoom, X, Y);
  }
  OnComplete(FHttpServerResponse::Create(MoveTemp(Png), TEXT("image/png")));
  return true;
}

void ATileHttpServerActor::NormalizeZoomSettings() {
  const int32 OldMinZoom = MinZoom;
  const int32 OldMaxZoom = MaxZoom;

  MinZoom = FMath::Clamp(MinZoom, 0, 30);
  MaxZoom = FMath::Clamp(MaxZoom, 0, 30);
  if (MaxZoom < MinZoom) {
    MaxZoom = MinZoom;
  }

  if (OldMinZoom != MinZoom || OldMaxZoom != MaxZoom) {
    UE_LOG(LogTileHttpServer, Warning,
           TEXT("Sanitized zoom range: %d..%d (was %d..%d)"), MinZoom, MaxZoom,
           OldMinZoom, OldMaxZoom);
  }
}

bool ATileHttpServerActor::RenderTileToPng(int32 Zoom, int32 X, int32 Y,
                                           TArray<uint8>& OutPng) {
  if (!TileCamera || !TileCamera->CaptureComponent ||
      !UTileMercatorLibrary::IsValidTile(Zoom, X, Y)) {
    return false;
  }

  const int32 YForCalc =
      bTileYIsTMS ? static_cast<int32>((int64{1} << Zoom) - 1 - Y) : Y;
  if (!TileCamera->ApplyTile(Zoom, X, YForCalc)) {
    return false;
  }

  const int32 Size = FMath::Clamp(TileSize, 16, 4096);
  if (!TileRenderTarget || TileRenderTarget->SizeX != Size ||
      TileRenderTarget->SizeY != Size) {
    TileRenderTarget = NewObject<UTextureRenderTarget2D>(this);
    // Linear (non-sRGB) target like UUnrealCamera: FinalColorLDR is already
    // gamma encoded by the tonemapper, so the bytes must be stored as-is.
    TileRenderTarget->InitCustomFormat(Size, Size, PF_B8G8R8A8, true);
    TileRenderTarget->ClearColor = FLinearColor::Black;
    TileRenderTarget->UpdateResourceImmediate(true);
  }

  USceneCaptureComponent2D* Capture = TileCamera->CaptureComponent;
  Capture->TextureTarget = TileRenderTarget;
  Capture->CaptureScene();

  FTextureRenderTargetResource* RenderResource =
      TileRenderTarget->GameThread_GetRenderTargetResource();
  if (!RenderResource) {
    return false;
  }

  TArray<FColor> Pixels;
  if (!RenderResource->ReadPixels(Pixels)) {
    return false;
  }

  for (FColor& Pixel : Pixels) {
    Pixel.A = 255;
  }

  const int32 Width = TileRenderTarget->SizeX;
  const int32 Height = TileRenderTarget->SizeY;

  IImageWrapperModule& ImageWrapperModule =
      FModuleManager::LoadModuleChecked<IImageWrapperModule>("ImageWrapper");
  TSharedPtr<IImageWrapper> ImageWrapper =
      ImageWrapperModule.CreateImageWrapper(EImageFormat::PNG);
  if (!ImageWrapper.IsValid()) {
    return false;
  }

  if (!ImageWrapper->SetRaw(Pixels.GetData(), Pixels.Num() * sizeof(FColor), Width,
                            Height, ERGBFormat::BGRA, 8)) {
    return false;
  }

  const auto Compressed = ImageWrapper->GetCompressed(100);
  OutPng.Reset();
  OutPng.Append(Compressed.GetData(), static_cast<int32>(Compressed.Num()));

  return OutPng.Num() > 0;
}

bool ATileHttpServerActor::LoadFileToArray(const FString& FilePath,
                                           TArray<uint8>& OutData) const {
  return FFileHelper::LoadFileToArray(OutData, *FilePath);
}

bool ATileHttpServerActor::SaveArrayToFile(const FString& FilePath,
                                           const TArray<uint8>& Data) const {
  IPlatformFile& PlatformFile = FPlatformFileManager::Get().GetPlatformFile();
  const FString Dir = FPaths::GetPath(FilePath);
  if (!PlatformFile.DirectoryExists(*Dir)) {
    PlatformFile.CreateDirectoryTree(*Dir);
  }

  return FFileHelper::SaveArrayToFile(Data, *FilePath);
}

FString ATileHttpServerActor::GetAbsoluteTileRoot() const {
  if (FPaths::IsRelative(TileRootDir)) {
    return FPaths::Combine(FPaths::ProjectSavedDir(), TileRootDir);
  }
  return TileRootDir;
}

FString ATileHttpServerActor::BuildTilePath(int32 Zoom, int32 X, int32 Y) const {
  const FString Root = GetAbsoluteTileRoot();
  return FPaths::Combine(Root, FString::FromInt(Zoom), FString::FromInt(X),
                         FString::Printf(TEXT("%d.png"), Y));
}

bool ATileHttpServerActor::TryParseTileIndex(const FString& Text,
                                             int32& OutValue) {
  if (Text.IsEmpty() || Text.Len() > 10) {
    return false;
  }
  for (const TCHAR Ch : Text) {
    if (!FChar::IsDigit(Ch)) {
      return false;
    }
  }
  const int64 Value = FCString::Atoi64(*Text);
  if (Value > MAX_int32) {
    return false;
  }
  OutValue = static_cast<int32>(Value);
  return true;
}
