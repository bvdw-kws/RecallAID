// Copyright (C) 2024 Van de Walle Bastien
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AID/RecallAIDAsset.h"
#include "Math/RandomStream.h"
#include "Simulation/AID/RecallAIDFragments.h"
#include "Utility/AID/RecallAIDSpawnInternal.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

using namespace Recall::AID::Utils::Private;

/**
 * Tests for RunSpawnFrame: one frame of spawn decisions with no world and no Mass.
 * Every group has zero initial delay and zero interval, so every ready group wants to spawn every frame.
 */
namespace
{
	struct FSpawnCall
	{
		int32 GroupIndex;
		int32 SpawnerIndex;
		int32 EntityCount;
	};

	struct FPlannerSetup
	{
		TStrongObjectPtr<URecallAIDAsset> Asset;
		FRecallAIDState State;
		FRandomStream RandomStream{ 1234 };
		FRecallAIDFragment Director;
		TArray<FMassEntityHandle> Spawners;
		TArray<FSpawnCall> Calls;

		FPlannerSetup(int32 GroupCount, int32 EntitiesPerGroup, int32 SpawnerCount, ERecallAIDSpawnScope Scope, int32 Budget)
		{
			Asset.Reset(NewObject<URecallAIDAsset>(GetTransientPackage()));
			Asset->MaxEntitiesSpawnedPerFrame = Budget;
			State.StateName = TEXT("Test");
			State.SpawnRule = ERecallAIDSpawnRule::Parallel;
			State.SpawnScope = Scope;
			for (int32 GroupIndex = 0; GroupIndex < GroupCount; GroupIndex++)
			{
				FRecallAIDSpawnGroup Group;
				Group.GroupName = *FString::Printf(TEXT("Group%d"), GroupIndex);
				Group.EntityCount = FInt32Interval(EntitiesPerGroup, EntitiesPerGroup);
				Group.InitialTimerRange = FVariableCollectionFloatRange(0.0f, 0.0f);
				Group.SpawnIntervalRange = FVariableCollectionFloatRange(0.0f, 0.0f);
				Asset->SpawnGroups.Add(Group);

				FRecallAIDStateGroupEntry Entry;
				Entry.SpawnGroupName = Group.GroupName;
				State.SpawnGroupEntries.Add(Entry);
			}
			for (int32 SpawnerIndex = 0; SpawnerIndex < SpawnerCount; SpawnerIndex++)
			{
				Spawners.Add(FMassEntityHandle(SpawnerIndex + 1, 1));
			}
			InitializeTimerSet(*Asset, RandomStream, Director.GlobalTimers);
		}

		/** Runs one frame and returns the spawns it requested. */
		TArray<FSpawnCall> RunFrame()
		{
			Calls.Reset();
			const FSpawnFrameInput Input{ *Asset, &State, nullptr, RandomStream, 1.0f / 60.0f, Spawners, nullptr, FMassEntityHandle() };
			RunSpawnFrame(Input, Director, [this](int32 GroupIndex, int32 SpawnerIndex, int32 EntityCount)
			{
				Calls.Add({ GroupIndex, SpawnerIndex, EntityCount });
				return EntityCount;
			});
			return Calls;
		}
	};

	constexpr EAutomationTestFlags PlannerTestFlags =
		EAutomationTestFlags::EditorContext | EAutomationTestFlags::ServerContext | EAutomationTestFlags::EngineFilter;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecallAIDBudgetCanSpawnTest, "Recall.AID.SpawnPlanner.BudgetCanSpawn", PlannerTestFlags)
bool FRecallAIDBudgetCanSpawnTest::RunTest(const FString& Parameters)
{
	FSpawnBudget Unlimited;
	TestTrue(TEXT("0 is unlimited"), Unlimited.CanSpawn(100000));

	FSpawnBudget Budget;
	Budget.MaxEntities = 5;
	TestTrue(TEXT("First spawn is always allowed, even over the budget"), Budget.CanSpawn(50));
	Budget.SpawnedEntities = 3;
	TestTrue(TEXT("Fits in the remaining budget"), Budget.CanSpawn(2));
	TestFalse(TEXT("Does not fit in the remaining budget"), Budget.CanSpawn(3));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecallAIDUnlimitedBudgetTest, "Recall.AID.SpawnPlanner.UnlimitedBudgetSpawnsEverything", PlannerTestFlags)
bool FRecallAIDUnlimitedBudgetTest::RunTest(const FString& Parameters)
{
	FPlannerSetup Setup(1, 2, 10, ERecallAIDSpawnScope::PerSpawner, 0);
	const TArray<FSpawnCall> Calls = Setup.RunFrame();
	TestEqual(TEXT("Every spawner spawns"), Calls.Num(), 10);
	TestEqual(TEXT("Mob count tracks every entity"), Setup.Director.MobCount, 20);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecallAIDGlobalBudgetTest, "Recall.AID.SpawnPlanner.GlobalBudgetDefersToNextFrame", PlannerTestFlags)
bool FRecallAIDGlobalBudgetTest::RunTest(const FString& Parameters)
{
	FPlannerSetup Setup(3, 1, 1, ERecallAIDSpawnScope::Global, 2);

	const TArray<FSpawnCall> Frame1 = Setup.RunFrame();
	TestEqual(TEXT("Frame 1 is capped by the budget"), Frame1.Num(), 2);
	TestEqual(TEXT("Refused group keeps its timer at zero"), Setup.Director.GlobalTimers.GroupInstances[2].SpawnTimer, 0.0f);
	TestFalse(TEXT("Refused group has not spawned"), Setup.Director.GlobalTimers.GroupInstances[2].bHasSpawned);

	const TArray<FSpawnCall> Frame2 = Setup.RunFrame();
	TestTrue(TEXT("Refused group spawns on the next frame"),
		Frame2.ContainsByPredicate([](const FSpawnCall& Call) { return Call.GroupIndex == 2; }));
	TestEqual(TEXT("Frame 2 is still capped"), Frame2.Num(), 2);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecallAIDOversizedGroupTest, "Recall.AID.SpawnPlanner.GroupLargerThanBudgetStillSpawns", PlannerTestFlags)
bool FRecallAIDOversizedGroupTest::RunTest(const FString& Parameters)
{
	FPlannerSetup Setup(1, 10, 3, ERecallAIDSpawnScope::PerSpawner, 4);

	const TArray<FSpawnCall> Calls = Setup.RunFrame();
	TestEqual(TEXT("Exactly one oversized spawn per frame"), Calls.Num(), 1);
	if (Calls.Num() == 1)
	{
		TestEqual(TEXT("The group keeps its full entity count"), Calls[0].EntityCount, 10);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecallAIDPerSpawnerRotationTest, "Recall.AID.SpawnPlanner.PerSpawnerBudgetRotatesSpawners", PlannerTestFlags)
bool FRecallAIDPerSpawnerRotationTest::RunTest(const FString& Parameters)
{
	// Budget of 2 entities, 5 spawners wanting 1 entity each every frame.
	FPlannerSetup Setup(1, 1, 5, ERecallAIDSpawnScope::PerSpawner, 2);

	TArray<int32> SpawnsPerSpawner;
	SpawnsPerSpawner.SetNumZeroed(5);
	TArray<int32> FirstFrameSpawners;
	for (int32 Frame = 0; Frame < 10; Frame++)
	{
		const TArray<FSpawnCall> Calls = Setup.RunFrame();
		TestEqual(*FString::Printf(TEXT("Frame %d spawns exactly the budget"), Frame), Calls.Num(), 2);
		for (const FSpawnCall& Call : Calls)
		{
			SpawnsPerSpawner[Call.SpawnerIndex]++;
			if (Frame == 1)
			{
				FirstFrameSpawners.Add(Call.SpawnerIndex);
			}
		}
	}

	TestFalse(TEXT("Frame 2 does not restart at spawner 0"), FirstFrameSpawners.Contains(0));
	for (int32 SpawnerIndex = 0; SpawnerIndex < 5; SpawnerIndex++)
	{
		TestEqual(*FString::Printf(TEXT("Spawner %d gets its fair share"), SpawnerIndex), SpawnsPerSpawner[SpawnerIndex], 4);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecallAIDMobLimitRotationTest, "Recall.AID.SpawnPlanner.MobLimitRotatesSpawners", PlannerTestFlags)
bool FRecallAIDMobLimitRotationTest::RunTest(const FString& Parameters)
{
	FPlannerSetup Setup(1, 1, 3, ERecallAIDSpawnScope::PerSpawner, 0);
	Setup.Asset->MobLimit = 1;

	const TArray<FSpawnCall> Frame1 = Setup.RunFrame();
	TestEqual(TEXT("Mob limit allows one spawn"), Frame1.Num(), 1);

	Setup.Director.MobCount = 0; // the mob died
	const TArray<FSpawnCall> Frame2 = Setup.RunFrame();
	TestEqual(TEXT("One spawn again"), Frame2.Num(), 1);
	if (Frame1.Num() == 1 && Frame2.Num() == 1)
	{
		TestNotEqual(TEXT("A different spawner gets the slot"), Frame2[0].SpawnerIndex, Frame1[0].SpawnerIndex);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FRecallAIDNoSpawnerTest, "Recall.AID.SpawnPlanner.NoAvailableSpawnerDoesNothing", PlannerTestFlags)
bool FRecallAIDNoSpawnerTest::RunTest(const FString& Parameters)
{
	FPlannerSetup Setup(2, 1, 0, ERecallAIDSpawnScope::Global, 0);
	TestEqual(TEXT("No spawn without spawners"), Setup.RunFrame().Num(), 0);
	TestEqual(TEXT("Mob count unchanged"), Setup.Director.MobCount, 0);
	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
