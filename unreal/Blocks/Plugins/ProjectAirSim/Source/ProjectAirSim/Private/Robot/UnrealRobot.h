// Copyright (C) Microsoft Corporation.
// Copyright (C) 2025 IAMAI CONSULTING CORP
//
// MIT License. All rights reserved.

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>

#include "Camera/CameraComponent.h"
#include "ChaosVehicleWheel.h"
#include "CoreMinimal.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/SpringArmComponent.h"
#include "Runtime/Core/Public/Templates/SharedPointer.h"
#include "Sensors/UnrealSensor.h"
#include "UnrealRobotJoint.h"
#include "UnrealRobotLink.h"
#include "core_sim/actor/robot.hpp"
#include "core_sim/actuators/rotor.hpp"
#include "core_sim/clock.hpp"
#include "core_sim/physics_common_types.hpp"
#include "core_sim/sensors/camera.hpp"
#include "core_sim/sensors/sensor.hpp"
#include "unreal_physics.hpp"

// comment so that generated.h is always the last include file with clang-format
#include "UnrealRobot.generated.h"

class AUnrealScene;
class FProjectAirSimVehicleSubstepSampler;
class UUnrealCamera;
class UChaosWheeledVehicleMovementComponent;
class USceneCaptureComponent2D;

// A usable default for permissive AWheeledVehiclePawn configurations that
// leave their wheel slots on the inert ChaosVehicleWheel base class. Custom
// wheel classes are never replaced.
UCLASS(NotBlueprintable)
class UProjectAirSimDefaultFrontVehicleWheel : public UChaosVehicleWheel {
  GENERATED_BODY()

 public:
  UProjectAirSimDefaultFrontVehicleWheel();
};

UCLASS(NotBlueprintable)
class UProjectAirSimDefaultRearVehicleWheel : public UChaosVehicleWheel {
  GENERATED_BODY()

 public:
  UProjectAirSimDefaultRearVehicleWheel();
};

UCLASS()
class AUnrealRobot : public AActor {
  GENERATED_BODY()

 public:
  explicit AUnrealRobot(const FObjectInitializer& ObjectInitialize);
  ~AUnrealRobot() override;

  void Initialize(const microsoft::projectairsim::Robot& InSimRobot,
                  microsoft::projectairsim::UnrealPhysicsBody* InPhysBody,
                  AUnrealScene* UnrealScene,
                  bool bCaptureUnrealPhysicsSubsteps);

  void Tick(float DeltaTime) override;

  void CalcCamera(float DeltaTime, FMinimalViewInfo& OutResult) override;

  UFUNCTION()
  void OnCollisionHit(UPrimitiveComponent* HitComponent, AActor* OtherActor,
                      UPrimitiveComponent* OtherComp, FVector NormalImpulse,
                      const FHitResult& Hit);

  const microsoft::projectairsim::Kinematics& GetKinematics() const;

  bool SetNextStreamingCapture();

  UUnrealCamera* GetActiveStreamingCamera();

  USceneCaptureComponent2D* GetActiveStreamingCapture();

  void SetViewportResolution();

  // Applies the next queued Chaos substep state at the requested simulation
  // time. Called immediately before the corresponding core_sim sensor update
  // so high-rate sensors observe sub-frame vehicle motion.
  bool ApplyProjectAirSimVehicleSubstepKinematics(TimeNano TargetTimestamp);

  // Returns the exact duration of the next queued Chaos physics substep.
  bool PeekProjectAirSimVehicleSubstepDelta(TimeNano& OutDeltaNanos);

 protected:
  void BeginPlay() override;

  void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

 private:
  typedef UUnrealRobotLink::ActuatedFTransform ActuatedFTransform;

 private:
  void InitializeId(const std::string& InId);

  void InitializeLinks(
      const std::vector<microsoft::projectairsim::Link>& InLinks,
      const std::set<std::string>& InRootLinks, bool bWithUnrealPhysics);

  std::pair<std::string, UUnrealRobotLink*> CreateLink(
      const microsoft::projectairsim::Link& InLink, bool IsRootLink,
      bool bWithUnrealPhysics);

  void InitializeJoints(
      const std::vector<microsoft::projectairsim::Joint>& InJoints);

  std::pair<std::string, UUnrealRobotJoint*> CreateJoint(
      const microsoft::projectairsim::Joint& InJoint);

  void InitializeSensors(
      const std::vector<
          std::reference_wrapper<microsoft::projectairsim::Sensor>>& InSensors);

  void SetRobotKinematics(const microsoft::projectairsim::Kinematics& InKin,
                          TimeNano InTimestamp);

  void SetActuatedTransforms(
      const microsoft::projectairsim::ActuatedTransforms& InActuatedTransforms,
      TimeNano DeltaSimtime);

  void MoveRobotToUnrealPose(bool bUseCollisionSweep);

  void ApplyActuatedTransforms();

  void SetExternalWrench(microsoft::projectairsim::Wrench InWrench);

  void UpdateCachedTerrainElevation();

  void InitializeProjectAirSimVehicle();

  bool SetParameter(int32 Index, float Value);

  bool SetThrottle(float Value);

  bool SetSteering(float Value);

  bool SetBrakes(float Value);

  bool QueueWheeledVehicleControl(int32 Index, float Value);

  // Chaos throttle in [-1, 1] plus brake in [0, 1]. A throttle against the
  // direction of travel brakes; once nearly stopped, a negative throttle
  // drives in reverse gear.
  void ApplyChaosThrottleAndBrake(float Throttle, float Brake);

  void ApplySteering(float Value);

  void TickProjectAirSimVehicle(float DeltaTime);

  void EnsureProjectAirSimVehicleSubstepSampler();

  void DrainProjectAirSimVehicleSubstepSamples();

  std::set<std::string> GetRootLinks(
      const std::vector<microsoft::projectairsim::Link>& InLinks,
      const std::vector<microsoft::projectairsim::Joint>& InJoints);

  UUnrealRobotLink* RobotRootLink;

  microsoft::projectairsim::Robot SimRobot;
  microsoft::projectairsim::UnrealPhysicsBody* SimPhysicsBody;
  std::map<std::string, UUnrealRobotLink*> RobotLinks;
  std::map<std::string, UUnrealRobotJoint*> RobotJoints;
  std::map<std::string, UUnrealSensor*> RobotSensors;

  TArray<UUnrealCamera*> StreamingCameras;
  int32 StreamingCameraActiveIdx = 0;

  AUnrealScene* UnrealScene;

  FCriticalSection UpdateMutex;

  bool bHasKinematicsUpdated = false;
  microsoft::projectairsim::Kinematics RobotKinematics;
  TimeNano KinematicsUpdatedTimeStamp = 0;

  bool bHasUnrealPoseUpdated = false;
  bool bIsMovingRootLink = false;  // hits come from our own sweep
  TimeNano UnrealPoseUpdatedTimeStamp = 0;

  TMap<FString, ActuatedFTransform> RobotActuatedTransforms;

  // Rotor display (pas.Robot.PropMaxDegPerFrame). Written by
  // SetActuatedTransforms on the sim thread right after each rotor step, read
  // by ApplyActuatedTransforms on the game thread, both under UpdateMutex.
  struct FRotorDisplay {
    microsoft::projectairsim::ActuatedTransform SimTransform;  // at SimAngle
    float SimAngle = 0.0f;   // rad, the rotor's angle after its last step
    float Speed = 0.0f;      // rad/s
    float MaxSpeed = 0.0f;   // rad/s
    float Direction = 1.0f;  // +1 or -1
    microsoft::projectairsim::Vector3 Normal =
        microsoft::projectairsim::Vector3(0.0f, 0.0f, -1.0f);
    float PendingTurn = 0.0f;   // rad turned in sim steps since the last frame
    float DisplayAngle = 0.0f;  // rad, the angle drawn
  };
  std::map<std::string, const microsoft::projectairsim::Rotor*> RotorsByLink;
  TMap<FString, FRotorDisplay> RotorDisplays;

  // For unreal-physics robots with unreal-vehicle-class: reference to the
  // ProjectAirSim vehicle AActor that provides its own physics simulation.
  UPROPERTY()
  AActor* ProjectAirSimVehicleActor = nullptr;

  // Cached pointer to the first physics-simulating UPrimitiveComponent on the
  // ProjectAirSim vehicle.  In many Blueprints the root is a plain
  // USceneComponent (DefaultSceneRoot) while the actual mesh that simulates
  // physics is a child.
  UPROPERTY()
  UPrimitiveComponent* ProjectAirSimVehicleComponent = nullptr;

  // Cached Chaos movement component for standard throttle/brake/steering
  // inputs, including visual and physical wheel steering.
  UPROPERTY()
  UChaosWheeledVehicleMovementComponent* ProjectAirSimVehicleMovement = nullptr;

  // Whether the actor accepts indexed parameter signals. Kinematics are always
  // read independently from Chaos or standard Unreal component state.
  bool bProjectAirSimVehicleHasInterface = false;
  bool bIsWheeledVehicle = false;
  bool bProjectAirSimVehicleParameterServiceRegistered = false;
  bool bWheeledVehicleControlServicesRegistered = false;
  bool bUnrealVehicleActuationModeLogged = false;
  bool bLastUnrealVehicleMechanicalSimEnabled = false;
  bool bWheeledVehicleActuationModeLogged = false;
  bool bLastWheeledVehicleMechanicalSimEnabled = false;
  bool bWheeledVehicleSimpleDriveLogged = false;
  TMap<int32, float> ProjectAirSimVehicleParameters;
  FProjectAirSimVehicleSubstepSampler* ProjectAirSimVehicleSubstepSampler =
      nullptr;
  bool bCaptureProjectAirSimVehicleSubsteps = false;
  bool bProjectAirSimVehicleSubstepSamplerStartFailureLogged = false;

  // Previous-tick state for finite-difference velocity/acceleration estimation
  // when the ProjectAirSim vehicle does not use Chaos physics.
  FVector PrevExtPosition = FVector::ZeroVector;
  FQuat PrevExtQuat = FQuat::Identity;
  bool bHasPrevExtState = false;
};
