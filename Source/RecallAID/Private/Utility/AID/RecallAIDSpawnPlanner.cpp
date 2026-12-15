// Copyright (C) 2024 Van de Walle Bastien
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0

#include "RecallAIDSpawnInternal.h"

#include "AID/RecallAIDAsset.h"
#include "Desync/RecallDesyncLog.h"

using namespace Recall::AID::Utils::Private;

void Recall::AID::Utils::Private::RunSpawnFrame(
	const FSpawnFrameInput& Input,
	FRecallAIDFragment& AIDFragment,
	FSpawnAtFunc SpawnAt)
{
	const int32 SpawnerCount = Input.AvailableSpawners.Num();
	if (SpawnerCount == 0)
	{
		return;
	}

	const URecallAIDAsset& AIDAsset = Input.AIDAsset;
	const FRandomStream& RandomStream = Input.RandomStream;
	const FSpawnRuleContext Rule{ AIDAsset, Input.CurrentAIDState, Input.AttributeSet, RandomStream, Input.DeltaTime };

	FSpawnBudget Budget;
	Budget.MaxEntities = AIDAsset.MaxEntitiesSpawnedPerFrame;

	// Set when a spawn is refused by the mob limit or the budget. Used to rotate the PerSpawner start index.
	bool bSpawnRefused = false;

	// Rolls the entity count, enforces the mob limit and the budget, then spawns.
	// FixedSpawnerIndex == INDEX_NONE: the spawner is picked at random among the available ones (Global scope).
	const auto TrySpawnGroup = [&](int32 GroupIndex, const FSpawnGroupConfiguration& Config, int32 FixedSpawnerIndex) -> bool
	{
		const FRecallAIDSpawnGroup& SpawnGroup = AIDAsset.SpawnGroups[GroupIndex];
		const int32 BaseEntityCount = RandomStream.RandRange(SpawnGroup.EntityCount.Min, SpawnGroup.EntityCount.Max);
		const int32 EntityCount = FMath::Max(1, FMath::RoundToInt(BaseEntityCount * Config.SpawnRateModifier));

#if RECALL_DESYNC_LOG
		RECALL_DESYNC_LOG_STR(Input.World, AIDSpawnGroupEntityCount,
			FString::Printf(TEXT("%s GroupIndex: %d, BaseEntityCount: %d, EntityCount: %d, MobCount: %d, MobLimit: %d, FrameSpawned: %d, FrameBudget: %d"),
			*Input.AIDEntity.DebugGetDescription(), GroupIndex, BaseEntityCount, EntityCount,
			AIDFragment.MobCount, AIDAsset.MobLimit, Budget.SpawnedEntities, Budget.MaxEntities));
#endif // RECALL_DESYNC_LOG

		if (AIDFragment.MobCount + EntityCount > AIDAsset.MobLimit || !Budget.CanSpawn(EntityCount))
		{
			bSpawnRefused = true;
			return false;
		}

		// This RNG call must stay after the entity count roll and before SpawnAt's position rolls (determinism).
		const int32 SpawnerIndex = FixedSpawnerIndex != INDEX_NONE
			? FixedSpawnerIndex
			: RandomStream.RandRange(0, SpawnerCount - 1);

#if RECALL_DESYNC_LOG
		RECALL_DESYNC_LOG_STR(Input.World, AIDSpawnEnemyGroup,
			FString::Printf(TEXT("%s GroupIndex: %d, EntityCount: %d, SpawnerIndex: %d, SpawnerCount: %d"),
			*Input.AIDEntity.DebugGetDescription(), GroupIndex, EntityCount, SpawnerIndex, SpawnerCount));
#endif // RECALL_DESYNC_LOG

		const int32 SpawnedCount = SpawnAt(GroupIndex, SpawnerIndex, EntityCount);
		AIDFragment.MobCount += SpawnedCount;
		Budget.SpawnedEntities += SpawnedCount;
		return SpawnedCount > 0;
	};

	// Runs the state's rule over one timer set. Parallel is the default rule.
	const bool bRandomWeightRule = Input.CurrentAIDState
		&& Input.CurrentAIDState->SpawnRule == ERecallAIDSpawnRule::RandomWeight;
	const auto RunRule = [&](FRecallAIDSpawnTimerSet& Timers, int32 FixedSpawnerIndex)
	{
		UpdateBurstMode(Rule, Timers);

		const auto TrySpawn = [&](int32 GroupIndex, const FSpawnGroupConfiguration& Config)
		{
			return TrySpawnGroup(GroupIndex, Config, FixedSpawnerIndex);
		};

		if (bRandomWeightRule)
		{
			ProcessRandomWeightRule(Rule, Timers, Input.World, Input.AIDEntity, TrySpawn);
		}
		else
		{
			ProcessParallelRule(Rule, Timers, Input.World, Input.AIDEntity, TrySpawn);
		}
	};

	if (!Input.CurrentAIDState || Input.CurrentAIDState->SpawnScope == ERecallAIDSpawnScope::Global)
	{
		RunRule(AIDFragment.GlobalTimers, INDEX_NONE);
		return;
	}

	// PerSpawner: every available spawner runs the rule on its own timers and spawns from itself.
	// Spawners on cooldown or out of range are not in the list, so their timers are frozen.
	// The mob limit and the budget are shared: iteration starts at the first spawner refused last frame
	// so the spawners at the front of the list do not always get priority.
	const int32 StartIndex = FMath::Max(0, AIDFragment.NextSpawnerStartIndex) % SpawnerCount;
	int32 FirstRefusedIndex = INDEX_NONE;
	for (int32 Offset = 0; Offset < SpawnerCount; Offset++)
	{
		const int32 SpawnerIndex = (StartIndex + Offset) % SpawnerCount;
		const FMassEntityHandle Spawner = Input.AvailableSpawners[SpawnerIndex];

		FRecallAIDSpawnTimerSet* Timers = AIDFragment.SpawnerTimers.Find(Spawner);
		if (!Timers)
		{
			Timers = &AIDFragment.SpawnerTimers.Add(Spawner);
			InitializeTimerSet(AIDAsset, RandomStream, *Timers);
		}

#if RECALL_DESYNC_LOG
		RECALL_DESYNC_LOG_STR(Input.World, AIDProcessSpawner,
			FString::Printf(TEXT("%s Spawner: %s, SpawnerIndex: %d, SpawnerTimerSetCount: %d"),
			*Input.AIDEntity.DebugGetDescription(), *Spawner.DebugGetDescription(), SpawnerIndex, AIDFragment.SpawnerTimers.Num()));
#endif // RECALL_DESYNC_LOG

		bSpawnRefused = false;
		RunRule(*Timers, SpawnerIndex);
		if (bSpawnRefused && FirstRefusedIndex == INDEX_NONE)
		{
			FirstRefusedIndex = SpawnerIndex;
		}
	}

	AIDFragment.NextSpawnerStartIndex = FirstRefusedIndex != INDEX_NONE ? FirstRefusedIndex : 0;
}
