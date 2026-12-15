#include "Pch.h"
#include "Framework/Scene/SceneTransitionRuntimeState.h"

namespace
{
	SceneTransitionRuntimeSnapshot g_snapshot{};
}

SceneTransitionRuntimeSnapshot SceneTransitionRuntimeState::Get()
{
	return g_snapshot;
}

bool SceneTransitionRuntimeState::IsActive()
{
	return g_snapshot.active;
}

void SceneTransitionRuntimeState::Set(const SceneTransitionRuntimeSnapshot& snapshot)
{
	g_snapshot = snapshot;
}

void SceneTransitionRuntimeState::Clear()
{
	g_snapshot = SceneTransitionRuntimeSnapshot{};
}
