// Copyright (C) 2026 IAMAI CONSULTING CORP. MIT License.
#pragma once

#include "CoreMinimal.h"
#include "Misc/Optional.h"
#include "Subsystems/WorldSubsystem.h"
#include "PASTileService.generated.h"

class ATileCameraActor;
class ATileHttpServerActor;

// State of the scene's "tile-server" (see docs/tile_actors.md).
struct PROJECTAIRSIM_API FPASTileServerStatus {
  bool bEnabled = false;  // The loaded scene asked for the tile server.
  bool bRunning = false;  // The HTTP route is bound and serving tiles.
  int32 Port = 0;
  FString Error;  // Why the server is not running; empty when it is.

  // URL to use as a QGroundControl custom map, e.g.
  // http://127.0.0.1:8080/tiles/{z}/{x}/{y}.png
  FString GetUrlTemplate() const;
};

// Owns the tile camera and tile HTTP server for the loaded scene. On load it
// reuses tile actors already placed in the level, or spawns them, links them,
// sets the port and starts the server. On unload it destroys the actors it
// spawned and gives level-placed actors back their own settings (restarting a
// level-placed server that was running). Game-thread only.
UCLASS()
class PROJECTAIRSIM_API UPASTileServiceSubsystem : public UWorldSubsystem {
  GENERATED_BODY()

 public:
  // Called by AUnrealSimLoader when a scene is loaded. Failures (for example a
  // port in use) are reported through GetStatus(), never thrown.
  void ApplySceneSettings(bool bEnabled, int32 Port, double OriginLatitude,
                          double OriginLongitude);

  // Stops the server and destroys the actors this subsystem spawned. Actors
  // placed in the level are kept and restored. Idempotent.
  void UnloadScene();

  const FPASTileServerStatus& GetStatus() const { return Status; }

  // Cache folder for tiles rendered for scenes, relative to the project's Saved
  // folder. Separate from the actors' default "Tiles" folder, so tiles a level
  // designer rendered there are never deleted.
  static const TCHAR* const TileCacheDir;

  virtual void Deinitialize() override;

 private:
  void ClearTileCache() const;

  // Settings of level-placed actors, restored by UnloadScene().
  struct FServerState {
    int32 Port = 0;
    FString TileRootDir;
    TWeakObjectPtr<ATileCameraActor> TileCamera;
    bool bRenderMissingTiles = false;
    bool bServeCachedTiles = true;
    bool bStartOnBeginPlay = true;
    bool bWasRunning = false;
  };
  struct FCameraState {
    double OriginLat = 0.0;
    double OriginLon = 0.0;
    bool bExposureCalibrated = false;
  };
  TOptional<FServerState> SavedServer;
  TOptional<FCameraState> SavedCamera;

  TWeakObjectPtr<ATileCameraActor> Camera;
  TWeakObjectPtr<ATileHttpServerActor> Server;
  TArray<TWeakObjectPtr<AActor>> SpawnedActors;
  FPASTileServerStatus Status;
};
