// Copyright (C) 2026 IAMAI CONSULTING CORP. MIT License.
#include "PASSceneConnector.h"

#include <exception>

#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

DEFINE_LOG_CATEGORY_STATIC(LogPASConnector, Log, All);

namespace {
struct FEntry {
  FGuid Handle;
  TSharedRef<IPASSceneConnector> Connector;
  TSharedPtr<FJsonObject> DefaultConfig;
};
struct FActive {
  FName Id;
  FPASSceneConnectorContext Context;
};
TMap<FName, FEntry> Registry;
TArray<FActive> Active;
uint64 NextLoadId = 0;

// Read IDs from tokens because deserialization collapses duplicate keys. Reuse the
// same set for default injection rather than validating the parsed keys again.
bool CollectUniqueConnectorIdsInText(const FString& Text,
                                    TSet<FName>& ConfigIds, FString& Error) {
  ConfigIds.Reset();
  auto Reader = TJsonReaderFactory<>::Create(Text);
  EJsonNotation Notation;
  constexpr int32 PluginConfigDepth = 2;
  int32 Depth = 0;
  bool InPlugins = false;
  while (Reader->ReadNext(Notation)) {
    const bool IsContainerEnd = Notation == EJsonNotation::ObjectEnd ||
                                Notation == EJsonNotation::ArrayEnd;
    const bool IsContainerStart = Notation == EJsonNotation::ObjectStart ||
                                  Notation == EJsonNotation::ArrayStart;
    if (InPlugins && Depth == PluginConfigDepth && !IsContainerEnd) {
      const FName Id(*Reader->GetIdentifier());
      if (ConfigIds.Contains(Id)) {
        Error = TEXT("Duplicate connector configuration: ") + Reader->GetIdentifier();
        return false;
      }
      ConfigIds.Add(Id);
    }
    if (IsContainerStart) {
      ++Depth;
      if (Depth == PluginConfigDepth && Notation == EJsonNotation::ObjectStart &&
          Reader->GetIdentifier() == TEXT("plugins-config")) {
        InPlugins = true;
      }
    } else if (IsContainerEnd) {
      if (Depth == PluginConfigDepth) InPlugins = false;
      --Depth;
    }
  }
  return true;
}

void ApplyMissingConnectorDefaults(FJsonObject& PluginConfig,
                                   const TSet<FName>& ExplicitConfigIds) {
  for (const auto& Pair : Registry) {
    if (Pair.Value.DefaultConfig.IsValid() &&
        !ExplicitConfigIds.Contains(Pair.Key)) {
      PluginConfig.SetObjectField(Pair.Key.ToString(), Pair.Value.DefaultConfig);
    }
  }
}

bool Parse(const FString& Text, TSharedPtr<FJsonObject>& PluginConfig,
           FString& Error) {
  TSharedPtr<FJsonObject> Root;
  if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) ||
      !Root.IsValid()) {
    Error = TEXT("Invalid scene JSON");
    return false;
  }
  PluginConfig = MakeShared<FJsonObject>();
  if (Root->HasField(TEXT("plugins-config"))) {
    const TSharedPtr<FJsonObject>* Object = nullptr;
    if (!Root->TryGetObjectField(TEXT("plugins-config"), Object)) {
      Error = TEXT("plugins-config must be an object");
      return false;
    }
    PluginConfig->Values = (*Object)->Values;
  }

  TSet<FName> ExplicitConfigIds;
  if (!CollectUniqueConnectorIdsInText(Text, ExplicitConfigIds, Error))
    return false;
  ApplyMissingConnectorDefaults(*PluginConfig, ExplicitConfigIds);
  return true;
}

void UnloadActive(int32 Index) {
  // Remove before calling external code so repeated cleanup is harmless.
  const FActive Item = Active[Index];
  Active.RemoveAt(Index);
  if (const FEntry* Entry = Registry.Find(Item.Id)) {
    const auto Connector = Entry->Connector;
    try {
      Connector->UnloadScene(Item.Context);
      UE_LOG(LogPASConnector, Display, TEXT("%s load=%llu unloaded"),
             *Item.Id.ToString(), Item.Context.LoadId);
    } catch (const std::exception& Exception) {
      UE_LOG(LogPASConnector, Error, TEXT("%s load=%llu cleanup failed: %hs"),
             *Item.Id.ToString(), Item.Context.LoadId, Exception.what());
    } catch (...) {
      UE_LOG(LogPASConnector, Error, TEXT("%s load=%llu cleanup failed"),
             *Item.Id.ToString(), Item.Context.LoadId);
    }
  }
}
}  // namespace

FGuid FPASSceneConnectors::RegisterConnector(
    FName Id, TSharedRef<IPASSceneConnector> Connector,
    TSharedPtr<FJsonObject> DefaultConfig) {
  check(IsInGameThread());
  if (Id.IsNone() || Registry.Contains(Id)) {
    UE_LOG(LogPASConnector, Error, TEXT("Duplicate/empty connector id: %s"),
           *Id.ToString());
    return {};
  }
  const FGuid Handle = FGuid::NewGuid();
  Registry.Add(Id, {Handle, Connector, DefaultConfig});
  UE_LOG(LogPASConnector, Display, TEXT("Registered %s"), *Id.ToString());
  return Handle;
}

void FPASSceneConnectors::UnregisterConnector(FGuid Handle) {
  check(IsInGameThread());
  FName Id;
  for (const auto& Pair : Registry) {
    if (Pair.Value.Handle == Handle) {
      Id = Pair.Key;
      break;
    }
  }
  if (Id.IsNone()) return;
  for (int32 Index = Active.Num() - 1; Index >= 0; --Index) {
    if (Active[Index].Id == Id) UnloadActive(Index);
  }
  Registry.Remove(Id);
  UE_LOG(LogPASConnector, Display, TEXT("Unregistered %s"), *Id.ToString());
}

bool FPASSceneConnectors::ValidateConfig(const FString& SceneJson,
                                         FString& Error) {
  check(IsInGameThread());
  Error.Reset();
  TSharedPtr<FJsonObject> PluginConfig;
  if (!Parse(SceneJson, PluginConfig, Error)) return false;
  for (const auto& Pair : PluginConfig->Values) {
    // UE 5.8 stores JSON keys as TSharedString; FString works on all engines.
    const FString Key(*Pair.Key);
    const FName Id(*Key);
    const FEntry* Entry = Registry.Find(Id);
    if (!Entry) {
      Error = TEXT("Unknown connector: ") + Key;
      return false;
    }
    if (Pair.Value->Type != EJson::Object) {
      Error = Key + TEXT(" configuration must be an object");
      return false;
    }
    FString Detail;
    bool Valid = false;
    try {
      Valid = Entry->Connector->ValidateConfig(*Pair.Value->AsObject(), Detail);
    } catch (const std::exception& Exception) {
      Detail = UTF8_TO_TCHAR(Exception.what());
    } catch (...) {
      Detail = TEXT("Unknown exception during validation");
    }
    if (!Valid) {
      Error = Key + TEXT(": ") +
              (Detail.IsEmpty() ? TEXT("Configuration rejected") : Detail);
      UE_LOG(LogPASConnector, Warning, TEXT("Validation failed: %s"), *Error);
      return false;
    }
  }
  return true;
}

bool FPASSceneConnectors::ApplyConfig(const FPASSceneConnectorContext& Input,
                                      const FString& SceneJson, FString& Error) {
  check(IsInGameThread());
  if (!ValidateConfig(SceneJson, Error)) return false;
  UWorld* World = Input.World;
  if (Active.ContainsByPredicate([World](const FActive& Item) {
        return Item.Context.World == World;
      })) {
    Error = TEXT("Unload the current scene before applying another configuration");
    return false;
  }
  TSharedPtr<FJsonObject> PluginConfig;
  if (!Parse(SceneJson, PluginConfig, Error)) return false;
  FPASSceneConnectorContext Context = Input;
  Context.LoadId = ++NextLoadId;
  for (const auto& Pair : PluginConfig->Values) {
    // UE 5.8 stores JSON keys as TSharedString; FString works on all engines.
    const FString Key(*Pair.Key);
    const FName Id(*Key);
    const auto Connector = Registry.FindChecked(Id).Connector;
    // Include the failing connector: it may have already created resources.
    Active.Add({Id, Context});
    FString Detail;
    bool Applied = false;
    try {
      Applied = Connector->ApplyConfig(Context, *Pair.Value->AsObject(), Detail);
    } catch (const std::exception& Exception) {
      Detail = UTF8_TO_TCHAR(Exception.what());
    } catch (...) {
      Detail = TEXT("Unknown exception during application");
    }
    if (!Applied) {
      Error = Key + TEXT(": ") +
              (Detail.IsEmpty() ? TEXT("Configuration application failed") : Detail);
      UE_LOG(LogPASConnector, Warning, TEXT("load=%llu %s"), Context.LoadId, *Error);
      UnloadScene(World);
      return false;
    }
    UE_LOG(LogPASConnector, Display, TEXT("%s load=%llu applied"), *Key,
           Context.LoadId);
  }
  return true;
}

void FPASSceneConnectors::UnloadScene(UWorld* World) {
  check(IsInGameThread());
  for (int32 Index = Active.Num() - 1; Index >= 0; --Index) {
    if (Active[Index].Context.World == World) UnloadActive(Index);
  }
}
