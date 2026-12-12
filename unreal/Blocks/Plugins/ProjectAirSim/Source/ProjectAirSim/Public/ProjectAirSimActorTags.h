#pragma once
#include "CoreMinimal.h"
// Opt-out for host-owned actors that must not appear in simulation object APIs.
namespace ProjectAirSimActorTags {
inline const FName ExcludeFromSceneQueries(
    TEXT("ProjectAirSim.ExcludeFromSceneQueries"));
}
