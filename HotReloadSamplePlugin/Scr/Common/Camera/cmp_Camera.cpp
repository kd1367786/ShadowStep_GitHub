#include "Pch.h"
#include "cmp_Camera.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

bool ECS::cmp_Camera::DrawProjectionEditor(const char* fovLabel)
{
	bool projectionChanged = false;
	projectionChanged |= ImGui::DragFloat(fovLabel, &fovDeg, 0.1f, 1.0f, 170.0f);
	projectionChanged |= ImGui::DragFloat("近クリップ面###Near Clip", &nearClip, 0.01f, 0.001f, 100.0f);
	projectionChanged |= ImGui::DragFloat("遠クリップ面###Far Clip", &farClip, 1.0f, 1.0f, 100000.0f);

	if (nearClip < 0.001f)
	{
		nearClip = 0.001f;
		projectionChanged = true;
	}
	if (farClip <= nearClip + 0.01f)
	{
		farClip = nearClip + 0.01f;
		projectionChanged = true;
	}

	if (projectionChanged)
	{
		projectionDirty = true;
	}
	return projectionChanged;
}

void ECS::cmp_Camera::DrawEditorPreviewControls(ECS::Entity ownerEntity, const char* idLabel)
{
	ImGui::SeparatorText("エディタでのカメラプレビュー");
	ImGui::PushID(idLabel ? idLabel : "Camera");
	const bool previewThis = CameraEditorPreviewRuntime::IsEditorPreviewTarget(ownerEntity);
	if (previewThis)
	{
		if (ImGui::Button("このカメラの視点を停止###Stop View From This Camera"))
		{
			CameraEditorPreviewRuntime::StopEditorPreview();
		}
		ImGui::TextDisabled("Edit中のGame画面をこのECS Camera視点で表示中です。Preview中はFreeCameraを一時的に無効化します。");
	}
	else
	{
		if (ImGui::Button("このカメラから表示###View From This Camera In Editor"))
		{
			CameraEditorPreviewRuntime::RequestEditorPreview(ownerEntity);
		}
		if (CameraEditorPreviewRuntime::IsEditorPreviewEnabled())
		{
			ImGui::SameLine();
			if (ImGui::SmallButton("他のカメラのプレビューを停止###Stop Other Camera Preview"))
			{
				CameraEditorPreviewRuntime::StopEditorPreview();
			}
		}
		ImGui::TextDisabled("Entityの座標やCameraのEnabledは変更せず、Edit中の描画カメラだけを切り替えます。");
	}
	ImGui::PopID();
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_Camera::ExposeToEditor()
{
	ImGui::TextDisabled("通常Camera / ノードなしでも動作");
	ImGui::Checkbox("有効###Enabled", &enabled);
	ImGui::DragInt("カメラの優先度###Camera Priority", &cameraPriority, 1.0f, -10000, 10000);
	ImGui::TextDisabled("同時に複数Cameraが有効な場合、この値が大きいCameraが描画に使われます。同値の場合は種類ごとの優先順（typeOrder）で決まります。");
	DrawProjectionEditor("FOV Deg");

	ImGui::Separator();
	ImGui::TextUnformatted("このComponentはEntityを移動しません。");
	ImGui::TextUnformatted("EntityのTransformをカメラTransformとして使用します。");
}

void ECS::cmp_Camera::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["cameraPriority"] = cameraPriority;
	SaveProjectionData(json, "fovDeg");
}

void ECS::cmp_Camera::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	cameraPriority = json.value("cameraPriority", cameraPriority);
	LoadProjectionData(json, "fovDeg");
}

namespace HRGen_cmp_Camera
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Camera);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1000;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Camera;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<cmp_Camera>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<cmp_Camera>(e))
		{
			w.Emplace<cmp_Camera>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<cmp_Camera>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<cmp_Camera>(e))
		{
			c->ExposeToEditor();
			c->DrawEditorPreviewControls(e, "cmp_Camera");
		}
	}
}

void Register_cmp_Camera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Camera,
		HRGen_cmp_Camera::kCategory,
		HRGen_cmp_Camera::kOrder,
		&HRGen_cmp_Camera::Has,
		&HRGen_cmp_Camera::Add,
		&HRGen_cmp_Camera::Remove,
		&HRGen_cmp_Camera::Draw);

	HOTRELOAD_REGISTER_ECS_COMPONENT_FACTORY_AUTO(cmp_Camera, HRGen_cmp_Camera::kOrder, ownerId);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Camera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Camera::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
