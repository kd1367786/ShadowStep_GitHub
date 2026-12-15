#include "Pch.h"
#include "Scr/Game/Integration/GameCommonIntegration.h"

#include "Scr/Common/Audio/SoundCueHooks.h"
#include "Scr/Common/Camera/CameraExtension.h"
#include "Scr/Common/Data/CsvDatabaseHooks.h"
#include "Scr/Common/Effect/EffectParameterHooks.h"
#include "Scr/Common/Node/NodeGraphExtensionHooks.h"
#include "Scr/Common/Render/AnimationPlaybackHooks.h"
#include "Scr/Common/Render/Light/LightVisibilityHooks.h"

namespace GameCommonIntegration
{
	void Install(Debug::NodeGraph::NodeGraphFunctionRegistry& nodeRegistry, uint64_t ownerId)
	{
		// 再Installされても二重登録にならないよう、先に同じownerの登録を外す。
		Uninstall(ownerId);

		Detail::InstallCamera(ownerId);
		Detail::InstallStage(nodeRegistry, ownerId);
		Detail::InstallPresentation(ownerId);
	}

	void Uninstall(uint64_t ownerId)
	{
		CameraExtension::UnregisterByOwner(ownerId);
		AnimationPlaybackHooks::UnregisterByOwner(ownerId);
		LightVisibilityHooks::UnregisterByOwner(ownerId);
		SoundCueHooks::UnregisterByOwner(ownerId);
		EffectParameterHooks::UnregisterByOwner(ownerId);
		CsvDatabaseHooks::UnregisterByOwner(ownerId);
		NodeGraphExtensionHooks::UnregisterByOwner(ownerId);
	}
}
