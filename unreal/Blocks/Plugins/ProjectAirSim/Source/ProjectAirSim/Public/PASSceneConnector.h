// Copyright (C) 2026 IAMAI CONSULTING CORP. MIT License.
#pragma once
#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

class UWorld;
struct FPASSceneConnectorContext {
  UWorld* World = nullptr;
  // Use this token to ignore asynchronous callbacks from previous loads.
  uint64 LoadId = 0;
};
// Callbacks run on the Game Thread. ValidateConfig must not mutate scene state.
// UnloadScene must be idempotent and must not throw or modify the registry.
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
  static FGuid RegisterConnector(FName Id,
                                 TSharedRef<IPASSceneConnector> Connector);
  static void UnregisterConnector(FGuid Handle);
  static bool ValidateConfig(const FString& SceneJson, FString& Error);
  static bool ApplyConfig(UWorld* World, const FString& SceneJson,
                          FString& Error);
  static void UnloadScene(UWorld* World);
};
