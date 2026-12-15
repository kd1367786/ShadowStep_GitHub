#include "Pch.h"
#include "Scr/Common/Node/SceneNodes/RuntimeFlushNodes.h"
#include "Scr/Common/Node/SceneNodes/SceneNodeShared.h"
#include "Scr/Common/Node/SceneNodes/ECSObjectLoadNodes.h"
#include "Scr/Common/Node/SceneNodes/DeleteObjectNodes.h"

namespace SceneNodes
{
	void RuntimeFlushNodes::EmitPendingSceneStartSignalsIfNeeded(ECS::World& world)
	{
		// Edit中やScene復元中はゲーム開始演出を絶対に発火しない。
		// F5でPlayに入った時だけ、現在SceneのNodeGraphへ開始Signalを渡す。
		if (!ShouldRunSceneStartNodeGraph()) return;

		SceneManager& manager = SceneManager::Instance();
		BaseScene* scene = manager.GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return;

		// 開始演出は Terrain/Camera/Fog などの初期描画準備が完了してから始める。
		// 重い Terrain で、演出カメラだけ先に動いて地面が後から出現する状態を防ぐ。
		// Ready になるまでは Signal を消費せず次フレームへ持ち越す。
		if (!manager.IsCurrentScenePresentationReady(&world)) return;

		const uint64_t sceneSerial = manager.GetSceneChangeSerial();
		auto& runtime = SceneStartRuntime();
		if (runtime.emittedSceneSerial == sceneSerial) return;
		runtime.emittedSceneSerial = sceneSerial;

		const SceneStartKind kind = ConsumeCurrentSceneStartMode();

		// 開始種別 Signal を配るだけにする。ゲーム固有の処理は NodeGraph の接続側で組む。
		world.View<cmp_NodeGraph>([&](ECS::Entity entity, cmp_NodeGraph&)
		{
			EmitSceneStartSignalsToEntity(world, entity, kind);
		});
	}

	void RuntimeFlushNodes::FlushPendingECSObjectLoads(ECS::World& world)
	{
		FlushPendingSceneObjectDeletes(world);

		auto& queue = PendingECSObjectLoadQueue();
		if (queue.empty()) return;

		std::vector<PendingECSObjectLoad> pending;
		pending.swap(queue);

		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world)
		{
			for (const auto& request : pending)
			{
				Debug::Logger::Instance().Info("NodeGraph", "Load ECS Object Save skipped: current scene/world is not available: %s", request.path.c_str());
			}
			return;
		}

		for (const auto& request : pending)
		{
			if (request.world != &world)
			{
				continue;
			}

			ECS::Entity loadedRoot{};
			ECS::ECSObject* loadedObject = scene->LoadECSObjectJsonFile(request.path, &loadedRoot);
			if (!loadedObject || !loadedRoot.IsValid() || !world.IsAlive(loadedRoot))
			{
				Debug::Logger::Instance().Info("NodeGraph", "Load ECS Object Save failed: %s", request.path.c_str());
				continue;
			}

			if (request.useCallerTransform)
			{
				MoveLoadedRootToCallerPosition(world, request.caller, loadedRoot);
			}

			Debug::Logger::Instance().Info("NodeGraph", "Loaded ECS Object Save: %s", request.path.c_str());
		}
	}
}
