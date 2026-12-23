// Copyright (C) 2024 Van de Walle Bastien
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
// http://www.apache.org/licenses/LICENSE-2.0

#pragma once

#include "CoreMinimal.h"

namespace Recall::AID::ProcessorGroupNames
{

	/** Starts, stops and pauses the directors from signals (PrePhysics). */
	const FName AIDSignal					= FName(TEXT("RecallAIDSignal"));

	/** Resets the spawn timers of the directors whose state changed (PrePhysics). */
	const FName AIDStateChange				= FName(TEXT("RecallAIDStateChange"));

	/** Spawn decisions of the directors, reads their attributes for the weights and intervals (PrePhysics). */
	const FName AIDSpawn					= FName(TEXT("RecallAIDSpawn"));

} // namespace Recall::AID::ProcessorGroupNames
