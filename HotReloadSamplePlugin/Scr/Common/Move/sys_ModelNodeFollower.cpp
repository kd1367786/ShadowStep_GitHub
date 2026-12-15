#include "Pch.h"
#include "Scr/Common/Move/sys_ModelNodeFollower.h"

#include "Scr/Common/Move/cmp_ModelNodeFollower.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace
{
	constexpr int kMaxHierarchyDepth = 64;

	bool IsFiniteFloat(float value)
	{
		return std::isfinite(value);
	}

	bool IsFiniteMatrix(const Math::Matrix& matrix)
	{
		DirectX::XMFLOAT4X4 stored{};
		DirectX::XMStoreFloat4x4(&stored, static_cast<DirectX::XMMATRIX>(matrix));
		const float* values = &stored._11;
		for (int i = 0; i < 16; ++i)
		{
			if (!IsFiniteFloat(values[i])) return false;
		}
		return true;
	}

	float SafeScale(float value)
	{
		if (!std::isfinite(value)) return 1.0f;
		if (std::fabs(value) < 0.0001f) return value < 0.0f ? -0.0001f : 0.0001f;
		return std::clamp(value, -1000.0f, 1000.0f);
	}

	float SafeDegrees(float value)
	{
		if (!std::isfinite(value)) return 0.0f;
		// 回転は360度周期なので固定上限で止めず、同値角へ畳み込む。
		// ImGuiで連続ドラッグしても±3600度で見た目が止まらない。
		return std::remainder(value, 360.0f);
	}

	Math::Matrix BuildFreshWorldMatrix(ECS::World& world, ECS::Entity entity, int depth = 0)
	{
		auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!transform) return Math::Matrix::Identity;

		const Math::Matrix local = transform->transform.GetLocalMatrixSM();
		if (!IsFiniteMatrix(local))
		{
			return IsFiniteMatrix(transform->world) ? transform->world : Math::Matrix::Identity;
		}

		if (depth >= kMaxHierarchyDepth) return local;

		const bool validParent =
			transform->hasParent &&
			transform->parent.IsValid() &&
			transform->parent != entity &&
			world.IsAlive(transform->parent) &&
			world.Has<ECS::TransformComponent>(transform->parent);
		if (!validParent) return local;

		const Math::Matrix parentWorld = BuildFreshWorldMatrix(world, transform->parent, depth + 1);
		const Math::Matrix worldMatrix = local * parentWorld;
		return IsFiniteMatrix(worldMatrix) ? worldMatrix : local;
	}

	Math::Matrix BuildOffsetMatrix(const ECS::cmp_ModelNodeFollower& follower)
	{
		const Math::Matrix scale = Math::Matrix::CreateScale(
			SafeScale(follower.scaleOffset.x),
			SafeScale(follower.scaleOffset.y),
			SafeScale(follower.scaleOffset.z));

		const float pitch = DirectX::XMConvertToRadians(SafeDegrees(follower.rotationOffsetDegrees.x));
		const float yaw = DirectX::XMConvertToRadians(SafeDegrees(follower.rotationOffsetDegrees.y));
		const float roll = DirectX::XMConvertToRadians(SafeDegrees(follower.rotationOffsetDegrees.z));
		const Math::Matrix rotation = Math::Matrix::CreateFromYawPitchRoll(yaw, pitch, roll);

		const float x = std::isfinite(follower.positionOffset.x) ? follower.positionOffset.x : 0.0f;
		const float y = std::isfinite(follower.positionOffset.y) ? follower.positionOffset.y : 0.0f;
		const float z = std::isfinite(follower.positionOffset.z) ? follower.positionOffset.z : 0.0f;
		const Math::Matrix translation = Math::Matrix::CreateTranslation(x, y, z);

		Math::Matrix result = scale * rotation * translation;
		if (follower.useAdditionalLocalMatrix)
		{
			const Math::Matrix additional(
				DirectX::XMLoadFloat4x4(&follower.additionalLocalMatrix));
			if (IsFiniteMatrix(additional))
				result = result * additional;
		}
		return result;
	}

	bool ResolveNodeLocalMatrix(
		ECS::cmp_ModelNodeFollower& follower,
		ECS::cmp_ModelRenderer& renderer,
		Math::Matrix& outNodeLocal,
		std::string& outError)
	{
		const std::shared_ptr<ModelWork> work = renderer.GetModelWorkShared();
		const std::shared_ptr<ModelData> data = work ? work->GetData() : renderer.GetModelDataShared();
		if (!data)
		{
			outError = "Parent model is not loaded";
			follower.InvalidateRuntimeCache();
			return false;
		}

		if (follower.modelNodeName.empty())
		{
			outError = "Model node is not selected";
			follower.InvalidateRuntimeCache();
			return false;
		}

		const std::uintptr_t modelToken = reinterpret_cast<std::uintptr_t>(data.get());
		const bool cacheValid =
			follower.runtimeModelToken == modelToken &&
			follower.runtimeCachedNodeName == follower.modelNodeName &&
			follower.runtimeNodeIndex >= 0 &&
			follower.runtimeNodeIndex < static_cast<int>(data->GetNodes().size());

		if (!cacheValid)
		{
			int nodeIndex = -1;
			if (work)
			{
				nodeIndex = work->FindNode(follower.modelNodeName);
			}
			else
			{
				const auto& nodes = data->GetNodes();
				for (size_t i = 0; i < nodes.size(); ++i)
				{
					if (nodes[i].name == follower.modelNodeName)
					{
						nodeIndex = static_cast<int>(i);
						break;
					}
				}
			}

			follower.runtimeModelToken = modelToken;
			follower.runtimeCachedNodeName = follower.modelNodeName;
			follower.runtimeNodeIndex = nodeIndex;
		}

		if (follower.runtimeNodeIndex < 0 ||
			follower.runtimeNodeIndex >= static_cast<int>(data->GetNodes().size()))
		{
			outError = "Model node was not found: " + follower.modelNodeName;
			return false;
		}

		DirectX::XMFLOAT4X4 nodeWorld{};
		if (work)
		{
			nodeWorld = work->GetNodeWorld(follower.runtimeNodeIndex);
		}
		else
		{
			nodeWorld = data->GetNodes()[static_cast<size_t>(follower.runtimeNodeIndex)].world;
		}

		outNodeLocal = Math::Matrix(DirectX::XMLoadFloat4x4(&nodeWorld));
		if (!IsFiniteMatrix(outNodeLocal))
		{
			outError = "Model node matrix is invalid";
			return false;
		}

		return true;
	}

	bool BuildFollowedWorld(
		const ECS::TransformComponent& transform,
		const Math::Matrix& targetWorld,
		const ECS::cmp_ModelNodeFollower& follower,
		Math::Matrix& outWorld,
		bool& outUsedDecomposeFallback)
	{
		outUsedDecomposeFallback = false;
		const Math::Matrix currentWorld = IsFiniteMatrix(transform.world)
			? transform.world
			: transform.transform.GetLocalMatrixSM();

		if (!IsFiniteMatrix(currentWorld) || !IsFiniteMatrix(targetWorld)) return false;

		// Positionだけなら行列の向き・非一様Scale・Shearを崩さずTranslationだけ差し替える。
		if (!follower.followRotation && !follower.followScale)
		{
			outWorld = currentWorld;
			if (follower.followPosition)
			{
				outWorld._41 = targetWorld._41;
				outWorld._42 = targetWorld._42;
				outWorld._43 = targetWorld._43;
			}
			return IsFiniteMatrix(outWorld);
		}

		Math::Vector3 currentScale{};
		Math::Vector3 currentPosition{};
		Math::Quaternion currentRotation{};
		Math::Vector3 targetScale{};
		Math::Vector3 targetPosition{};
		Math::Quaternion targetRotation{};

		// SimpleMath::Matrix::Decompose is non-const in this DirectXTK version.
		// Decompose working copies so the const source matrices remain unchanged.
		Math::Matrix currentDecomposeWorld = currentWorld;
		Math::Matrix targetDecomposeWorld = targetWorld;
		const bool currentOk = currentDecomposeWorld.Decompose(currentScale, currentRotation, currentPosition);
		const bool targetOk = targetDecomposeWorld.Decompose(targetScale, targetRotation, targetPosition);
		if (currentOk && targetOk)
		{
			const Math::Vector3 finalScale = follower.followScale ? targetScale : currentScale;
			const Math::Quaternion finalRotation = follower.followRotation ? targetRotation : currentRotation;
			const Math::Vector3 finalPosition = follower.followPosition ? targetPosition : currentPosition;

			outWorld =
				Math::Matrix::CreateScale(finalScale) *
				Math::Matrix::CreateFromQuaternion(finalRotation) *
				Math::Matrix::CreateTranslation(finalPosition);
			return IsFiniteMatrix(outWorld);
		}

		// Node/親の非一様ScaleでDecomposeできない場合でも、Position追従は維持する。
		// Rotation/Scale両方を追従する指定ならtarget行列そのものを使える。
		outUsedDecomposeFallback = true;
		if (follower.followRotation && follower.followScale)
		{
			outWorld = targetWorld;
			if (!follower.followPosition)
			{
				outWorld._41 = currentWorld._41;
				outWorld._42 = currentWorld._42;
				outWorld._43 = currentWorld._43;
			}
			return IsFiniteMatrix(outWorld);
		}

		outWorld = currentWorld;
		if (follower.followPosition)
		{
			outWorld._41 = targetWorld._41;
			outWorld._42 = targetWorld._42;
			outWorld._43 = targetWorld._43;
		}
		return IsFiniteMatrix(outWorld);
	}

	bool ApplyFollowerEntity(
		ECS::World& world,
		ECS::Entity entity,
		ECS::cmp_ModelNodeFollower& follower,
		ECS::TransformComponent& transform)
	{
		const bool snapRequested = follower.requestSnap;
		if (snapRequested) follower.requestSnap = false;
		if (!follower.enabled && !snapRequested)
		{
			follower.runtimeStatus = "Disabled";
			return false;
		}

		if (!follower.followPosition && !follower.followRotation && !follower.followScale)
		{
			follower.runtimeStatus = "No follow axis is enabled";
			return false;
		}

		const bool validParent =
			transform.hasParent &&
			transform.parent.IsValid() &&
			transform.parent != entity &&
			world.IsAlive(transform.parent);
		if (!validParent)
		{
			follower.runtimeStatus = "Parent Entity is required";
			return false;
		}

		auto* parentTransform = world.Get<ECS::TransformComponent>(transform.parent);
		auto* parentRenderer = world.Get<ECS::cmp_ModelRenderer>(transform.parent);
		if (!parentTransform)
		{
			follower.runtimeStatus = "Parent TransformComponent is missing";
			return false;
		}
		if (!parentRenderer)
		{
			follower.runtimeStatus = "Parent cmp_ModelRenderer is missing";
			follower.InvalidateRuntimeCache();
			return false;
		}

		Math::Matrix nodeLocal = Math::Matrix::Identity;
		std::string resolveError;
		if (!ResolveNodeLocalMatrix(follower, *parentRenderer, nodeLocal, resolveError))
		{
			follower.runtimeStatus = std::move(resolveError);
			return false;
		}

		// TransformHierarchySystem(order 0)の後にPlayer等がlocal TRSを書き換える場合があるため、
		// cached worldを盲信せず、現在のlocal階層からfresh worldを組み直す。
		const Math::Matrix currentFreshWorld = BuildFreshWorldMatrix(world, entity);
		if (IsFiniteMatrix(currentFreshWorld))
		{
			transform.world = currentFreshWorld;
		}

		const Math::Matrix parentWorld = BuildFreshWorldMatrix(world, transform.parent);
		const Math::Matrix targetWorld = BuildOffsetMatrix(follower) * nodeLocal * parentWorld;
		if (!IsFiniteMatrix(targetWorld))
		{
			follower.runtimeStatus = "Resolved node world matrix is invalid";
			return false;
		}

		Math::Matrix followedWorld = Math::Matrix::Identity;
		bool usedDecomposeFallback = false;
		if (!BuildFollowedWorld(transform, targetWorld, follower, followedWorld, usedDecomposeFallback))
		{
			follower.runtimeStatus = "Failed to build followed world matrix";
			return false;
		}

		Math::Matrix inverseParent = parentWorld;
		inverseParent = inverseParent.Invert();
		if (!IsFiniteMatrix(inverseParent))
		{
			follower.runtimeStatus = "Parent world matrix is not invertible";
			return false;
		}

		const Math::Matrix local = followedWorld * inverseParent;
		if (!IsFiniteMatrix(local))
		{
			follower.runtimeStatus = "Resolved local matrix is invalid";
			return false;
		}

		// TransformHierarchySystemは通常Update前に既に走っているため、localだけでなくworldも更新する。
		// F3停止中のInspector即時反映でも、次の描画が同じworldを参照できる。
		transform.transform.SetLocalMatrix(local);
		transform.world = followedWorld;
		transform.dirty = false;

		follower.runtimeStatus = usedDecomposeFallback
			? "Following node (position-safe fallback)"
			: "Following parent model node";
		return true;
	}


}

void ECS::sys_ModelNodeFollower::PostUpdate(World& world, float /*dt*/)
{
	Apply(world);
}

void ECS::sys_ModelNodeFollower::EditorPreview(World& world, float /*dt*/)
{
	Apply(world);
}

bool ECS::sys_ModelNodeFollower::ApplyEntityNow(World& world, Entity entity)
{
	if (!entity.IsValid() || !world.IsAlive(entity)) return false;
	auto* follower = world.Get<cmp_ModelNodeFollower>(entity);
	auto* transform = world.Get<TransformComponent>(entity);
	if (!follower || !transform) return false;
	return ApplyFollowerEntity(world, entity, *follower, *transform);
}

void ECS::sys_ModelNodeFollower::Apply(World& world)
{
	world.View<cmp_ModelNodeFollower, TransformComponent>(
		[&](Entity entity, cmp_ModelNodeFollower& follower, TransformComponent& transform)
		{
			ApplyFollowerEntity(world, entity, follower, transform);
		});
}

namespace HRGen_sys_ModelNodeFollower
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_ModelNodeFollower);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_ModelNodeFollower>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_ModelNodeFollower(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// PostUpdate内でCollisionNode(250)・EffectEmitter(968)より前。Update phaseは全て完了済み。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
			host,
			"Default",
			sys_ModelNodeFollower,
			150,
			&HRGen_sys_ModelNodeFollower::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_ModelNodeFollower, &HRGen_sys_ModelNodeFollower::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_ModelNodeFollower::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_ModelNodeFollower::kTypeKey);
		host.Log(message.c_str());
	}
}
