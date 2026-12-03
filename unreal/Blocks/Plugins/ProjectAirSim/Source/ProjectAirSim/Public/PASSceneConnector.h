// Copyright (C) 2026 IAMAI CONSULTING CORP. MIT License.
#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class UWorld;
struct FPASSceneConnectorContext {
  UWorld* World = nullptr;
  // Use this token to ignore asynchronous callbacks from previous loads.
  uint64 LoadId = 0;
  FVector HomeGeoPoint = FVector::ZeroVector;  // latitude, longitude, altitude
  bool bVRMode = false;
  // True when the loaded JSON text matches the configured default scene JSON.
  // This also includes an explicitly supplied identical default configuration.
  bool bDefaultScene = false;
};
// Callbacks run on the Game Thread. ValidateConfig must not mutate scene state.
// Callbacks must not modify the registry or re-enter scene lifecycle operations.
// UnloadScene must be idempotent and must not throw.
class IPASSceneConnector {
 public:
  virtual ~IPASSceneConnector() = default;
  virtual bool ValidateConfig(const FJsonObject& Config,
                              FString& Error) const = 0;
  virtual bool ApplyConfig(const FPASSceneConnectorContext& Context,
                           const FJsonObject& Config, FString& Error) = 0;
  virtual void UnloadScene(const FPASSceneConnectorContext& Context) = 0;
};
// Registry and callbacks are game-thread-only. Modules survive scene reloads.
class PROJECTAIRSIM_API FPASSceneConnectors {
 public:
  // Null default keeps explicit opt-in; an object enables omitted scenes.
  // Explicit scene configuration replaces the default object.
  static FGuid RegisterConnector(FName Id,
                                 TSharedRef<IPASSceneConnector> Connector,
                                 TSharedPtr<FJsonObject> DefaultConfig = nullptr);
  static void UnregisterConnector(FGuid Handle);
  static bool ValidateConfig(const FString& SceneJson, FString& Error);
  // Applied before Unreal actors finish spawning, preserving environment setup.
  // The registry assigns LoadId; the input token is ignored.
  static bool ApplyConfig(const FPASSceneConnectorContext& Context,
                          const FString& SceneJson, FString& Error);
  static void UnloadScene(UWorld* World);
};
