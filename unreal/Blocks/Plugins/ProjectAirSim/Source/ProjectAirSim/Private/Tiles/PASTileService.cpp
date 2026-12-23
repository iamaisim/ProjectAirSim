// Copyright (C) 2026 IAMAI CONSULTING CORP. MIT License.
#include "PASTileService.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "Tiles/TileCameraActor.h"
#include "Tiles/TileHttpServerActor.h"

DEFINE_LOG_CATEGORY_STATIC(LogPASTileService, Log, All);

const TCHAR* const UPASTileServiceSubsystem::TileCacheDir = TEXT("PASTileServer");

FString FPASTileServerStatus::GetUrlTemplate() const {
  return FString::Printf(TEXT("http://127.0.0.1:%d/tiles/{z}/{x}/{y}.png"), Port);
}

namespace {

// Returns the first actor of type T in the world, or spawns one. Logs when the
// level contains more than one, since only the first is used.
template <typename T>
T* FindOrSpawn(UWorld& World, bool& bOutSpawned) {
  T* Found = nullptr;
  int32 Count = 0;
  for (TActorIterator<T> It(&World); It; ++It) {
    if (!IsValid(*It)) continue;
    if (!Found) Found = *It;
    ++Count;
  }
  if (Count > 1) {
    UE_LOG(LogPASTileService, Warning,
           TEXT("%d %s actors in the level; using %s."), Count,
           *T::StaticClass()->GetName(), *Found->GetName());
  }
  bOutSpawned = Found == nullptr;
  if (Found) return Found;

  // Deferred, so properties are set before BeginPlay; see FinishSpawning().
  return World.SpawnActorDeferred<T>(
      T::StaticClass(), FTransform::Identity, nullptr, nullptr,
      ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
}

}  // namespace

void UPASTileServiceSubsystem::ApplySceneSettings(bool bEnabled, int32 Port,
                                                  double OriginLatitude,
                                                  double OriginLongitude) {
  UnloadScene();
  Status = FPASTileServerStatus();
  Status.bEnabled = bEnabled;
  Status.Port = Port;
  if (!bEnabled) return;

  UWorld* World = GetWorld();
  if (!World) {
    Status.Error = TEXT("Tile server has no world to run in.");
    return;
  }

  // The cache is keyed only by z/x/y, so tiles of a previous scene would be
  // served for this one.
  ClearTileCache();

  bool bCameraSpawned = false;
  ATileCameraActor* TileCamera = FindOrSpawn<ATileCameraActor>(*World, bCameraSpawned);
  bool bServerSpawned = false;
  ATileHttpServerActor* TileServer =
      FindOrSpawn<ATileHttpServerActor>(*World, bServerSpawned);
  if (!TileCamera || !TileServer) {
    Status.Error = TEXT("Tile server actors could not be created.");
    UE_LOG(LogPASTileService, Error, TEXT("%s"), *Status.Error);
    if (bCameraSpawned && TileCamera) TileCamera->Destroy();
    if (bServerSpawned && TileServer) TileServer->Destroy();
    return;
  }

  if (!bCameraSpawned) {
    SavedCamera = FCameraState{TileCamera->OriginLat, TileCamera->OriginLon,
                               TileCamera->bExposureCalibrated};
  }
  if (!bServerSpawned) {
    FServerState State;
    State.Port = TileServer->Port;
    State.TileRootDir = TileServer->TileRootDir;
    State.TileCamera = TileServer->TileCamera;
    State.bRenderMissingTiles = TileServer->bRenderMissingTiles;
    State.bServeCachedTiles = TileServer->bServeCachedTiles;
    State.bStartOnBeginPlay = TileServer->bStartOnBeginPlay;
    State.bWasRunning = TileServer->IsServerRunning();
    SavedServer = State;
  }

  TileCamera->OriginLat = OriginLatitude;
  TileCamera->OriginLon = OriginLongitude;
  // Measure exposure again for this scene before the first tile.
  TileCamera->bExposureCalibrated = false;

  // A level-placed server may already be serving its own port.
  TileServer->StopServer();
  TileServer->Port = Port;
  TileServer->TileRootDir = TileCacheDir;
  TileServer->TileCamera = TileCamera;
  TileServer->bRenderMissingTiles = true;
  TileServer->bServeCachedTiles = true;
  TileServer->bStartOnBeginPlay = false;

  if (bCameraSpawned) {
    TileCamera->FinishSpawning(FTransform::Identity);
    SpawnedActors.Add(TileCamera);
  }
  if (bServerSpawned) {
    TileServer->FinishSpawning(FTransform::Identity);
    SpawnedActors.Add(TileServer);
  }
  Camera = TileCamera;
  Server = TileServer;

  Status.bRunning = TileServer->StartServer();
  Status.Error = TileServer->LastError;
  if (Status.bRunning) {
    UE_LOG(LogPASTileService, Log,
           TEXT("Tile server ready (%s camera, %s server): %s"),
           bCameraSpawned ? TEXT("spawned") : TEXT("reused"),
           bServerSpawned ? TEXT("spawned") : TEXT("reused"),
           *Status.GetUrlTemplate());
  } else {
    UE_LOG(LogPASTileService, Warning, TEXT("Tile server not started: %s"),
           *Status.Error);
  }
}

void UPASTileServiceSubsystem::UnloadScene() {
  if (ATileHttpServerActor* TileServer = Server.Get()) {
    TileServer->StopServer();
    if (SavedServer.IsSet()) {
      const FServerState& State = SavedServer.GetValue();
      TileServer->Port = State.Port;
      TileServer->TileRootDir = State.TileRootDir;
      TileServer->TileCamera = State.TileCamera.Get();
      TileServer->bRenderMissingTiles = State.bRenderMissingTiles;
      TileServer->bServeCachedTiles = State.bServeCachedTiles;
      TileServer->bStartOnBeginPlay = State.bStartOnBeginPlay;
      if (State.bWasRunning && !TileServer->StartServer()) {
        UE_LOG(LogPASTileService, Warning,
               TEXT("Level tile server %s could not restart: %s"),
               *TileServer->GetName(), *TileServer->LastError);
      }
    }
  }
  if (ATileCameraActor* TileCamera = Camera.Get()) {
    if (SavedCamera.IsSet()) {
      TileCamera->OriginLat = SavedCamera->OriginLat;
      TileCamera->OriginLon = SavedCamera->OriginLon;
      TileCamera->bExposureCalibrated = SavedCamera->bExposureCalibrated;
    }
  }
  SavedServer.Reset();
  SavedCamera.Reset();
  for (const TWeakObjectPtr<AActor>& Actor : SpawnedActors) {
    if (Actor.IsValid()) Actor->Destroy();
  }
  SpawnedActors.Reset();
  Camera.Reset();
  Server.Reset();
  Status.bRunning = false;
}

void UPASTileServiceSubsystem::Deinitialize() {
  // The world is going away: restore settings, but do not restart servers.
  if (SavedServer.IsSet()) SavedServer->bWasRunning = false;
  UnloadScene();
  Super::Deinitialize();
}

void UPASTileServiceSubsystem::ClearTileCache() const {
  const FString Dir = FPaths::Combine(FPaths::ProjectSavedDir(), TileCacheDir);
  if (IFileManager::Get().DirectoryExists(*Dir) &&
      !IFileManager::Get().DeleteDirectory(*Dir, /*RequireExists=*/false,
                                           /*Tree=*/true)) {
    UE_LOG(LogPASTileService, Warning, TEXT("Could not clear tile cache %s"),
           *Dir);
  }
}
