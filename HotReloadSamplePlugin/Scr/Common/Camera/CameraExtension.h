#pragma once

// 汎用カメラ(sys_Camera / FPS / TPS / Camera系ノード / 設定UI) の拡張窓口。
//
// Common 側はゲーム固有のカメラ型（例: PlayerCamera, StageViewCamera）や
// ゲーム演出（死亡カメラ・揺れ）を一切 include しない。
// ゲーム側は以下を登録して、汎用カメラ機能へ参加する。
//   - Provider             : 追加のカメラComponent型（候補提出・有効/無効・設定反映・Inspector表示）
//   - WorldMatrixModifier  : 描画に使うカメラ行列だけに掛ける加工（揺れ・演出カメラなど）
//   - DefaultFollowTarget  : FPS/TPS の「既定の追従対象」（旧: 最初のPlayer）の解決

#include <algorithm>
#include <cstdint>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Scr/Common/Camera/cmp_Camera.h"
#include "Scr/Common/Integration/HookList.h"

namespace CameraExtension
{
	// sys_Camera が PreDraw でカメラ候補を受け取る窓口。
	class RuntimeCameraSink
	{
	public:
		virtual ~RuntimeCameraSink() = default;

		// 追従計算を別Systemで済ませ、Runtime行列を持つカメラを1件提出する。
		// enabled / runtimeValid / Editor Preview 判定、射影の準備は sys_Camera 側で行う。
		// typeOrder は同じ Priority の時の優先順。applyFovOffset はユーザー設定の FOV 補正を掛けるか。
		virtual void SubmitRuntimeCamera(
			ECS::Entity entity,
			cmp_Camera& camera,
			bool runtimeValid,
			const Math::Matrix& runtimeWorld,
			int typeOrder,
			bool applyFovOffset) = 0;
	};

	// m_runtimeCameraValid / m_runtimeCameraWorld を持つカメラ型をまとめて提出するヘルパー。
	template <class CameraT>
	void SubmitRuntimeCamerasOfType(ECS::World& world, RuntimeCameraSink& sink, int typeOrder, bool applyFovOffset)
	{
		world.View<CameraT>([&](ECS::Entity entity, CameraT& camera)
			{
				sink.SubmitRuntimeCamera(entity, camera, camera.m_runtimeCameraValid, camera.m_runtimeCameraWorld, typeOrder, applyFovOffset);
			});
	}

	// 設定UIなどからカメラへ一括反映する汎用設定。
	enum class CameraSetting : int
	{
		LookSensitivity = 0, // TPS系の視点感度
		FovDeg = 1,          // 視野角
	};

	// ゲーム側が追加するカメラComponent型1種類ぶんの振る舞い。未使用の関数は nullptr でよい。
	struct Provider
	{
		// Inspector/ログ表示用の型名。文字列リテラルなど寿命の長いものを渡す。
		const char* typeName = nullptr;

		// PreDraw で候補を提出する。
		void (*submitCandidates)(ECS::World& world, RuntimeCameraSink& sink) = nullptr;

		// 対象Entityがこの型のカメラを持つか / 有効か。
		bool (*hasCamera)(ECS::World& world, ECS::Entity entity) = nullptr;
		bool (*isCameraEnabled)(ECS::World& world, ECS::Entity entity) = nullptr;

		// Camera.Control / Camera.BlendTo からの有効/無効切替。
		// signalReceiver は演出完了Signalなどを返したいEntity（ノードの実行元）。
		void (*setCameraEnabled)(ECS::World& world, ECS::Entity entity, bool enabled, ECS::Entity signalReceiver) = nullptr;

		// Blend完了時などに keepEntity 以外のこの型のカメラを無効化する。
		void (*disableAllExcept)(ECS::World& world, ECS::Entity keepEntity) = nullptr;

		// 設定UIからの一括反映。
		void (*applySetting)(ECS::World& world, CameraSetting setting, float value) = nullptr;

		// Camera系ノードのInspectorへ状態を追記する（ImGui）。
		void (*drawInspectorStatus)(ECS::World& world, ECS::Entity entity) = nullptr;
	};

	using WorldMatrixModifierFn = Math::Matrix(*)(const Math::Matrix& cameraWorld);

	// 既定の追従対象を返す。見つからなければ false。
	using DefaultFollowTargetFn = bool(*)(ECS::World& world, ECS::Entity& outEntity);

	namespace Detail
	{
		struct ModifierEntry
		{
			int order = 0;
			WorldMatrixModifierFn fn = nullptr;
		};

		inline CommonHooks::HookList<Provider>& MutableProviders()
		{
			static CommonHooks::HookList<Provider> list;
			return list;
		}

		inline CommonHooks::HookList<ModifierEntry>& MutableModifiers()
		{
			static CommonHooks::HookList<ModifierEntry> list;
			return list;
		}

		inline CommonHooks::HookList<DefaultFollowTargetFn>& MutableFollowTargetResolvers()
		{
			static CommonHooks::HookList<DefaultFollowTargetFn> list;
			return list;
		}
	}

	inline void RegisterProvider(uint64_t ownerId, const Provider& provider)
	{
		Detail::MutableProviders().Add(ownerId, provider);
	}

	// order が小さいものから順に掛ける。
	inline void RegisterWorldMatrixModifier(uint64_t ownerId, WorldMatrixModifierFn fn, int order = 0)
	{
		if (!fn) return;
		Detail::MutableModifiers().Add(ownerId, Detail::ModifierEntry{ order, fn });
	}

	inline void RegisterDefaultFollowTargetResolver(uint64_t ownerId, DefaultFollowTargetFn fn)
	{
		if (!fn) return;
		Detail::MutableFollowTargetResolvers().Add(ownerId, fn);
	}

	inline size_t UnregisterByOwner(uint64_t ownerId)
	{
		return Detail::MutableProviders().RemoveByOwner(ownerId) +
			Detail::MutableModifiers().RemoveByOwner(ownerId) +
			Detail::MutableFollowTargetResolvers().RemoveByOwner(ownerId);
	}

	template <class Fn>
	void ForEachProvider(Fn&& fn)
	{
		Detail::MutableProviders().ForEach(fn);
	}

	inline Math::Matrix ApplyWorldMatrixModifiers(const Math::Matrix& cameraWorld)
	{
		const auto& entries = Detail::MutableModifiers().Entries();
		if (entries.empty()) return cameraWorld;

		std::vector<Detail::ModifierEntry> sorted;
		sorted.reserve(entries.size());
		for (const auto& entry : entries) sorted.push_back(entry.value);
		std::stable_sort(sorted.begin(), sorted.end(),
			[](const Detail::ModifierEntry& a, const Detail::ModifierEntry& b) { return a.order < b.order; });

		Math::Matrix result = cameraWorld;
		for (const auto& modifier : sorted)
		{
			if (modifier.fn) result = modifier.fn(result);
		}
		return result;
	}

	// 既定の追従対象。登録が無い/見つからない場合は無効Entityを返す。
	inline ECS::Entity ResolveDefaultFollowTarget(ECS::World& world)
	{
		for (const auto& entry : Detail::MutableFollowTargetResolvers().Entries())
		{
			ECS::Entity entity{};
			if (entry.value && entry.value(world, entity) && entity.IsValid() && world.IsAlive(entity))
			{
				return entity;
			}
		}
		return {};
	}

	// --- Provider 横断ヘルパー（Camera系ノード・設定UI用） ---

	inline bool AnyProviderHasCamera(ECS::World& world, ECS::Entity entity)
	{
		bool found = false;
		ForEachProvider([&](const Provider& provider)
			{
				if (!found && provider.hasCamera && provider.hasCamera(world, entity)) found = true;
			});
		return found;
	}

	inline bool AnyProviderCameraEnabled(ECS::World& world, ECS::Entity entity)
	{
		bool enabled = false;
		ForEachProvider([&](const Provider& provider)
			{
				if (!enabled && provider.isCameraEnabled && provider.isCameraEnabled(world, entity)) enabled = true;
			});
		return enabled;
	}

	inline void SetProviderCamerasEnabled(ECS::World& world, ECS::Entity entity, bool enabled, ECS::Entity signalReceiver)
	{
		ForEachProvider([&](const Provider& provider)
			{
				if (provider.setCameraEnabled && (!provider.hasCamera || provider.hasCamera(world, entity)))
				{
					provider.setCameraEnabled(world, entity, enabled, signalReceiver);
				}
			});
	}

	inline void DisableProviderCamerasExcept(ECS::World& world, ECS::Entity keepEntity)
	{
		ForEachProvider([&](const Provider& provider)
			{
				if (provider.disableAllExcept) provider.disableAllExcept(world, keepEntity);
			});
	}

	inline void ApplyProviderSetting(ECS::World& world, CameraSetting setting, float value)
	{
		ForEachProvider([&](const Provider& provider)
			{
				if (provider.applySetting) provider.applySetting(world, setting, value);
			});
	}

	inline void SubmitProviderCandidates(ECS::World& world, RuntimeCameraSink& sink)
	{
		ForEachProvider([&](const Provider& provider)
			{
				if (provider.submitCandidates) provider.submitCandidates(world, sink);
			});
	}

	inline void DrawProviderInspectorStatus(ECS::World& world, ECS::Entity entity)
	{
		ForEachProvider([&](const Provider& provider)
			{
				if (provider.drawInspectorStatus && (!provider.hasCamera || provider.hasCamera(world, entity)))
				{
					provider.drawInspectorStatus(world, entity);
				}
			});
	}
}
