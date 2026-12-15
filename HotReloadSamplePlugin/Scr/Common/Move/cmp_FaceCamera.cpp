#include "Pch.h"
#include "Scr/Common/Move/cmp_FaceCamera.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace ECS
{
	class sys_FaceCamera final : public ISystem
	{
	public:
		SystemPhaseMask GetPhaseMask() const override
		{
			// TransformHierarchySystem(order 0) より前に Transform を更新する。
			// Draw中に向きを変えると、描画キュー・Velocity・カリングの途中でWorldが揺れるため危険。
			return PhaseBit(SystemPhase::Update) | PhaseBit(SystemPhase::EditorPreview);
		}

		void Update(World& world, float /*dt*/) override
		{
			Apply(world);
		}

		void EditorPreview(World& world, float /*dt*/) override
		{
			Apply(world);
		}

	private:
		static bool IsFiniteVec3(const Math::Vector3& v)
		{
			return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
		}

		static float SafeDegree(float v)
		{
			return std::isfinite(v) ? std::clamp(v, -360.0f, 360.0f) : 0.0f;
		}

		static bool TryGetCameraPosition(Math::Vector3& out)
		{
			if (const Camera* camera = Camera::GetActiveCamera())
			{
				const auto& m = camera->GetCameraMatrix();
				const Math::Vector3 pos(m._41, m._42, m._43);
				if (IsFiniteVec3(pos))
				{
					out = pos;
					return true;
				}
			}

			DirectX::XMFLOAT3 cached{};
			if (ShaderManager::Instance().Standard().TryGetSceneCameraPosition(cached))
			{
				const Math::Vector3 pos(cached.x, cached.y, cached.z);
				if (IsFiniteVec3(pos))
				{
					out = pos;
					return true;
				}
			}

			return false;
		}

		static Math::Vector3 ResolveWorldPosition(const TransformComponent& tr)
		{
			const Math::Vector3 fromWorld(tr.world._41, tr.world._42, tr.world._43);
			if (IsFiniteVec3(fromWorld)) return fromWorld;
			return tr.transform.position;
		}

		static void Apply(World& world)
		{
			if (world.IsInitializationPass()) return;

			Math::Vector3 cameraPos{};
			if (!TryGetCameraPosition(cameraPos)) return;

			world.View<cmp_FaceCamera, TransformComponent>([&](Entity /*e*/, cmp_FaceCamera& face, TransformComponent& tr)
				{
					if (!face.enabled) return;

					face.forwardAxis = std::clamp(face.forwardAxis, 0, 3);
					if (!std::isfinite(face.minDistance)) face.minDistance = 0.001f;
					face.minDistance = std::clamp(face.minDistance, 0.0001f, 100.0f);

					const Math::Vector3 worldPos = ResolveWorldPosition(tr);
					if (!IsFiniteVec3(worldPos)) return;

					face.SyncLegacyYawOnly();

					Math::Vector3 toCamera = cameraPos - worldPos;
					if (!face.affectRotationX) toCamera.y = 0.0f;

					const float lenSq = toCamera.x * toCamera.x + toCamera.y * toCamera.y + toCamera.z * toCamera.z;
					const float minSq = face.minDistance * face.minDistance;
					if (!std::isfinite(lenSq) || lenSq <= minSq) return;

					const float invLen = 1.0f / std::sqrt(lenSq);
					toCamera.x *= invLen;
					toCamera.y *= invLen;
					toCamera.z *= invLen;

					const float horizontalLen = std::sqrt(std::max(toCamera.x * toCamera.x + toCamera.z * toCamera.z, 0.0f));
					if (!std::isfinite(horizontalLen) || horizontalLen <= 0.000001f) return;

					float pitch = face.affectRotationX ? -std::atan2(toCamera.y, horizontalLen) : tr.transform.rotation.x;
					float yaw = std::atan2(toCamera.x, toCamera.z) + cmp_FaceCamera::AxisYawOffsetRadians(face.forwardAxis);
					float roll = tr.transform.rotation.z;

					pitch += DirectX::XMConvertToRadians(SafeDegree(face.rotationOffsetDegrees.x));
					yaw += DirectX::XMConvertToRadians(SafeDegree(face.rotationOffsetDegrees.y));
					roll += DirectX::XMConvertToRadians(SafeDegree(face.rotationOffsetDegrees.z));

					if (!std::isfinite(pitch) || !std::isfinite(yaw) || !std::isfinite(roll)) return;

					const Math::Vector3 oldRotation = tr.transform.rotation;
					Math::Vector3 nextRotation = oldRotation;
					if (face.affectRotationX) nextRotation.x = pitch;
					if (face.affectRotationY) nextRotation.y = yaw;
					if (face.affectRotationZ) nextRotation.z = roll;
					constexpr float kEpsilon = 0.00001f;
					if (std::fabs(oldRotation.x - nextRotation.x) < kEpsilon &&
						std::fabs(oldRotation.y - nextRotation.y) < kEpsilon &&
						std::fabs(oldRotation.z - nextRotation.z) < kEpsilon)
					{
						return;
					}

					tr.transform.rotation = nextRotation;
					tr.transform.matrixMode = false;
					tr.transform.MarkDirty();
					tr.dirty = true;
				});
		}
	};
}


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_FaceCamera::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["yawOnly"] = yawOnly;
	json["affectRotationX"] = affectRotationX;
	json["affectRotationY"] = affectRotationY;
	json["affectRotationZ"] = affectRotationZ;
	json["forwardAxis"] = std::clamp(forwardAxis, 0, 3);
	json["rotationOffsetDegrees"] = Json::array({ rotationOffsetDegrees.x, rotationOffsetDegrees.y, rotationOffsetDegrees.z });
	json["minDistance"] = std::clamp(minDistance, 0.0001f, 100.0f);
	json["writeVelocity"] = writeVelocity;
	json["castShadow"] = castShadow;
	json["registerDxr"] = registerDxr;
}

void ECS::cmp_FaceCamera::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	yawOnly = json.value("yawOnly", yawOnly);
	affectRotationX = json.value("affectRotationX", !yawOnly);
	affectRotationY = json.value("affectRotationY", true);
	affectRotationZ = json.value("affectRotationZ", false);
	SyncLegacyYawOnly();
	forwardAxis = std::clamp(json.value("forwardAxis", forwardAxis), 0, 3);
	LoadVec3(json, "rotationOffsetDegrees", rotationOffsetDegrees);
	minDistance = std::clamp(json.value("minDistance", minDistance), 0.0001f, 100.0f);
	writeVelocity = json.value("writeVelocity", writeVelocity);
	castShadow = json.value("castShadow", castShadow);
	registerDxr = json.value("registerDxr", registerDxr);
}

void ECS::cmp_FaceCamera::ExposeToEditor()
{
	ImGui::Checkbox("有効###Enabled", &enabled);
	if (ImGui::Checkbox("Yaw のみ###Yaw Only", &yawOnly))
	{
		if (yawOnly)
		{
			affectRotationX = false;
			affectRotationY = true;
			affectRotationZ = false;
		}
		else
		{
			affectRotationX = true;
			affectRotationY = true;
		}
	}
	if (ImGui::IsItemHovered())
	{
		ImGui::BeginTooltip();
		ImGui::TextUnformatted("ON: Y軸だけ回転します。OFF: X/Y/Zの対象軸を個別に選びます。");
		ImGui::EndTooltip();
	}

	ImGui::Checkbox("X軸に反映###Affect X", &affectRotationX);
	ImGui::SameLine();
	ImGui::Checkbox("Y軸に反映###Affect Y", &affectRotationY);
	ImGui::SameLine();
	ImGui::Checkbox("Z軸に反映###Affect Z", &affectRotationZ);
	SyncLegacyYawOnly();

	const char* forwardItems[] = { "＋Z（既定）", "-Z", "+X", "-X" };
	forwardAxis = std::clamp(forwardAxis, 0, 3);
	ImGui::Combo("モデル前方軸###Model Forward Axis", &forwardAxis, forwardItems, IM_ARRAYSIZE(forwardItems));
	if (ImGui::IsItemHovered())
	{
		ImGui::BeginTooltip();
		ImGui::TextUnformatted("モデルの正面が横を向く場合は、ここを切り替えてください。");
		ImGui::EndTooltip();
	}

	ImGui::DragFloat3("回転オフセット (度)###Rotation Offset (deg)", &rotationOffsetDegrees.x, 0.1f, -360.0f, 360.0f, "%.2f");
	if (!std::isfinite(rotationOffsetDegrees.x)) rotationOffsetDegrees.x = 0.0f;
	if (!std::isfinite(rotationOffsetDegrees.y)) rotationOffsetDegrees.y = 0.0f;
	if (!std::isfinite(rotationOffsetDegrees.z)) rotationOffsetDegrees.z = 0.0f;
	rotationOffsetDegrees.x = std::clamp(rotationOffsetDegrees.x, -360.0f, 360.0f);
	rotationOffsetDegrees.y = std::clamp(rotationOffsetDegrees.y, -360.0f, 360.0f);
	rotationOffsetDegrees.z = std::clamp(rotationOffsetDegrees.z, -360.0f, 360.0f);
	ImGui::DragFloat("最小距離###Min Distance", &minDistance, 0.001f, 0.0001f, 100.0f, "%.4f");
	if (!std::isfinite(minDistance)) minDistance = 0.001f;
	minDistance = std::clamp(minDistance, 0.0001f, 100.0f);

	ImGui::SeparatorText("描画の安全設定");
	ImGui::Checkbox("速度情報を書き込む###Write Velocity", &writeVelocity);
	ImGui::SameLine();
	ImGui::Checkbox("影を落とす###Cast Shadow", &castShadow);
	ImGui::SameLine();
	ImGui::Checkbox("DXRに登録###Register DXR", &registerDxr);
	ImGui::TextWrapped("既定ではカメラ追従を見た目専用として扱い、Velocity / Shadow / DXR登録へ流しません。影や反射が必要なEntityだけONにしてください。");

	ImGui::TextWrapped("カメラに正面を向けるコンポーネントです。Affect ZをONにするとZ軸回転もノード/ImGuiから管理できます。");
}

namespace HRGen_cmp_FaceCamera
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_FaceCamera);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = -80;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Transform;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_FaceCamera>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_FaceCamera>(e))
		{
			w.Emplace<ECS::cmp_FaceCamera>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_FaceCamera>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_FaceCamera>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_FaceCamera>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_FaceCamera>(e);
		if (!c) c = w.Emplace<ECS::cmp_FaceCamera>(e);
		if (c) c->LoadData(in);
	}

	static void InstallFaceCameraSystem(ECS::World& world)
	{
		world.AddSystem<ECS::sys_FaceCamera>();
	}
}

void Register_cmp_FaceCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_FaceCamera,
		HRGen_cmp_FaceCamera::kCategory,
		HRGen_cmp_FaceCamera::kOrder,
		&HRGen_cmp_FaceCamera::Has,
		&HRGen_cmp_FaceCamera::Add,
		&HRGen_cmp_FaceCamera::Remove,
		&HRGen_cmp_FaceCamera::Draw);

	bool systemRegistered = false;
	if (host.RegisterEcsInstaller)
	{
		systemRegistered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_FaceCamera, -30, &HRGen_cmp_FaceCamera::InstallFaceCameraSystem);
	}

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_FaceCamera::kTypeKey,
		HRGen_cmp_FaceCamera::kOrder,
		ownerId,
		&HRGen_cmp_FaceCamera::Has,
		&HRGen_cmp_FaceCamera::Add,
		&HRGen_cmp_FaceCamera::Save,
		&HRGen_cmp_FaceCamera::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_FaceCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_FaceCamera::kTypeKey);
		host.Log(message.c_str());
		if (systemRegistered)
		{
			host.Log("Registered HotReload ECS system: sys_FaceCamera");
		}
	}


}
