// Copyright (C) 2024 Van de Walle Bastien
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0

#include "RecallAIDSpawnInternal.h"

#include "AID/RecallAIDAsset.h"
#include "Desync/RecallDesyncLog.h"

using namespace Recall::AID::Utils::Private;

/** ScheduleNextSpawnGroup, with the inputs of the decision in the desync log. */
static bool ScheduleNextSpawnGroupWithLog(
	const FSpawnRuleContext& Rule,
	FRecallAIDSpawnTimerSet& Timers,
	const UWorld* World,
	const FMassEntityHandle& AIDEntity)
{
#if RECALL_DESYNC_LOG
	FString WeightString;
	if (Rule.CurrentAIDState)
	{
		for (const FRecallAIDStateGroupEntry& GroupEntry : Rule.CurrentAIDState->SpawnGroupEntries)
		{
			const float Weight = Recall::AID::Utils::GetSpawnGroupEntryWeight(GroupEntry, Rule.AttributeSet);
			WeightString += FString::Printf(TEXT("%s=%f "), *GroupEntry.SpawnGroupName.ToString(), Weight);
		}
	}
	const int32 Seed = Rule.RandomStream.GetCurrentSeed();
#endif // RECALL_DESYNC_LOG

	const bool bScheduled = ScheduleNextSpawnGroup(Rule, Timers);

#if RECALL_DESYNC_LOG
	RECALL_DESYNC_LOG_STR(World, AIDScheduleNextSpawnGroup,
		FString::Printf(TEXT("%s Seed: %d, Weights: %s, SelectedGroupIndex: %d"),
		*AIDEntity.DebugGetDescription(), Seed, *WeightString, Timers.PendingGroupIndex));
#endif // RECALL_DESYNC_LOG

	return bScheduled;
}

void Recall::AID::Utils::Private::ProcessParallelRule(
	const FSpawnRuleContext& Rule,
	FRecallAIDSpawnTimerSet& Timers,
	const UWorld* World,
	const FMassEntityHandle& AIDEntity,
	FTrySpawnGroupFunc TrySpawnGroup)
{
	// Iteration starts at the first group refused last frame (per-frame budget or mob limit),
	// so the groups at the front of the asset do not always get priority.
	const int32 GroupCount = Rule.AIDAsset.SpawnGroups.Num();
	if (GroupCount == 0)
	{
		return;
	}

	const int32 StartIndex = FMath::Max(0, Timers.NextGroupStartIndex) % GroupCount;
	int32 FirstRefusedIndex = INDEX_NONE;

	for (int32 Offset = 0; Offset < GroupCount; Offset++)
	{
		const int32 GroupIndex = (StartIndex + Offset) % GroupCount;
		if (!Timers.GroupInstances.IsValidIndex(GroupIndex))
		{
			continue;
		}

		FRecallAIDSpawnGroupInstance& Instance = Timers.GroupInstances[GroupIndex];
		const FSpawnGroupConfiguration Config = GetSpawnGroupConfiguration(
			Rule.AIDAsset.SpawnGroups[GroupIndex], Rule.CurrentAIDState);
		if (!Config.bGroupEnabled || (Config.bBurstMode && Instance.bBurstCompleted))
		{
			continue;
		}

#if RECALL_DESYNC_LOG
		RECALL_DESYNC_LOG_STR(World, AIDSpawnGroupTiming,
			FString::Printf(TEXT("%s Rule: Parallel, GroupIndex: %d, SpawnTimer: %f"),
			*AIDEntity.DebugGetDescription(), GroupIndex, Instance.SpawnTimer));
#endif // RECALL_DESYNC_LOG

		if (!ProcessSpawnTiming(Instance.SpawnTimer, Config, Rule.DeltaTime))
		{
			continue;
		}

		if (!TrySpawnGroup(GroupIndex, Config))
		{
			if (FirstRefusedIndex == INDEX_NONE)
			{
				FirstRefusedIndex = GroupIndex;
			}
			continue;
		}

		Instance.bHasSpawned = true;
		if (Config.bBurstMode && FMath::IsNearlyZero(Config.BurstDuration))
		{
			Instance.bBurstCompleted = true;
			continue;
		}

		Instance.SpawnTimer = RollSpawnInterval(Rule, GroupIndex);
	}

	Timers.NextGroupStartIndex = FirstRefusedIndex != INDEX_NONE ? FirstRefusedIndex : 0;
}

void Recall::AID::Utils::Private::ProcessRandomWeightRule(
	const FSpawnRuleContext& Rule,
	FRecallAIDSpawnTimerSet& Timers,
	const UWorld* World,
	const FMassEntityHandle& AIDEntity,
	FTrySpawnGroupFunc TrySpawnGroup)
{
	if (!Timers.IsSpawnTimerInitialized() && !ScheduleNextSpawnGroupWithLog(Rule, Timers, World, AIDEntity))
	{
		return;
	}

	if (!Rule.AIDAsset.SpawnGroups.IsValidIndex(Timers.PendingGroupIndex)
		|| !Timers.GroupInstances.IsValidIndex(Timers.PendingGroupIndex))
	{
		Timers.PendingGroupIndex = INDEX_NONE;
		return;
	}

	int32 GroupIndex = Timers.PendingGroupIndex;
	FSpawnGroupConfiguration Config = GetSpawnGroupConfiguration(
		Rule.AIDAsset.SpawnGroups[GroupIndex], Rule.CurrentAIDState);

	// A state edit may have disabled the selected group while its timer was running.
	if (!Config.bGroupEnabled)
	{
		Timers.PendingGroupIndex = INDEX_NONE;
		if (!ScheduleNextSpawnGroupWithLog(Rule, Timers, World, AIDEntity))
		{
			return;
		}

		GroupIndex = Timers.PendingGroupIndex;
		Config = GetSpawnGroupConfiguration(Rule.AIDAsset.SpawnGroups[GroupIndex], Rule.CurrentAIDState);
	}

	FRecallAIDSpawnGroupInstance& SelectedInstance = Timers.GroupInstances[GroupIndex];
	const bool bTimingAllowsSpawn = ProcessSpawnTiming(SelectedInstance.SpawnTimer, Config, Rule.DeltaTime);
#if RECALL_DESYNC_LOG
	RECALL_DESYNC_LOG_STR(World, AIDSpawnGroupTiming,
		FString::Printf(TEXT("%s Rule: RandomWeight, GroupIndex: %d, bTimingAllowsSpawn: %s, SpawnTimer: %f"),
		*AIDEntity.DebugGetDescription(), GroupIndex,
		*Recall::Desync::Conv_BoolToString(bTimingAllowsSpawn), SelectedInstance.SpawnTimer));
#endif // RECALL_DESYNC_LOG

	if (!bTimingAllowsSpawn || !TrySpawnGroup(GroupIndex, Config))
	{
		return;
	}

	SelectedInstance.bHasSpawned = true;
	Timers.PendingGroupIndex = INDEX_NONE;
	ScheduleNextSpawnGroupWithLog(Rule, Timers, World, AIDEntity);
}
