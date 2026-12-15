#include "Pch.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"
#include "Framework/Core/Easing.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockState.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockDraw.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectProgress.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLayout.h"

using namespace StageSelectSignals;

namespace StageSelectRuntime
{
	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			// 判定できない時にTransformを書き換えると編集中の配置を壊すため、安全側で止める。
			return false;
		}
	}
	CarouselViewport ResolveViewport()
	{
		CarouselViewport out{};
		if (!ImGui::GetCurrentContext()) return out;

		if (EditorRuntimeState::IsEditorUiVisible())
		{
			const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
			if (gameViewport.IsValid())
			{
				const auto& vp = gameViewport;
				out.x = vp.x;
				out.y = vp.y;
				out.width = vp.width;
				out.height = vp.height;
				out.valid = vp.width > 1.0f && vp.height > 1.0f;
				out.drawList = EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport) ? vp.drawList : nullptr;
				return out;
			}
		}

		ImGuiViewport* mainViewport = ImGui::GetMainViewport();
		out.x = mainViewport ? mainViewport->Pos.x : 0.0f;
		out.y = mainViewport ? mainViewport->Pos.y : 0.0f;
		out.width = mainViewport ? mainViewport->Size.x : ImGui::GetIO().DisplaySize.x;
		out.height = mainViewport ? mainViewport->Size.y : ImGui::GetIO().DisplaySize.y;
		out.valid = out.width > 1.0f && out.height > 1.0f;
		if (mainViewport && GImGui && GImGui->CurrentWindow)
		{
			out.drawList = ImGui::GetForegroundDrawList(mainViewport);
		}
		return out;
	}
	float ResolveUiScale(const CarouselViewport& viewport)
	{
		const float sx = viewport.width / 1280.0f;
		const float sy = viewport.height / 720.0f;
		return std::clamp((std::min)(sx, sy), 0.55f, 2.0f);
	}
	namespace
	{

	BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}
	}

	ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name)
	{
		if (name.empty() || name == "self" || name == "Self" || name == "this" || name == "This")
		{
			return self;
		}

		if (BaseScene* scene = CurrentSceneForWorld(world))
		{
			for (auto& obj : scene->GetECSGameObjects())
			{
				if (!obj.IsValid()) continue;
				const ECS::Entity entity = obj.Handle();
				if (!world.IsAlive(entity)) continue;
				if (obj.GetName() == name) return entity;
			}
		}
		return {};
	}
	void DrawEntityNameSelector(Debug::NodeGraph::FunctionContext& context, std::string& value, const char* label)
	{
		ImGui::PushID(label);
		const std::string preview = value.empty() ? std::string("self / this") : value;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			const bool selfSelected = value.empty() || value == "self" || value == "this";
			if (ImGui::Selectable("自分自身###self / this", selfSelected)) value.clear();
			if (context.world)
			{
				if (BaseScene* scene = CurrentSceneForWorld(*context.world))
				{
					for (auto& obj : scene->GetECSGameObjects())
					{
						if (!obj.IsValid()) continue;
						const std::string& objectName = obj.GetName();
						if (objectName.empty()) continue;
						const bool selected = value == objectName;
						if (ImGui::Selectable(objectName.c_str(), selected)) value = objectName;
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::PopID();
	}
	bool ProjectToNdc(const Math::Vector3& worldPos, ImVec2& outNdc)
	{
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return false;

		using namespace DirectX;
		const XMFLOAT3 p{ worldPos.x, worldPos.y, worldPos.z };
		const XMMATRIX vp = camera->GetCameraViewMatrix() * camera->GetProjMatrix();
		const XMVECTOR clip = XMVector3TransformCoord(XMLoadFloat3(&p), vp);

		XMFLOAT3 ndc{};
		XMStoreFloat3(&ndc, clip);
		if (!std::isfinite(ndc.x) || !std::isfinite(ndc.y) || !std::isfinite(ndc.z)) return false;
		// カメラの後ろに回った点は投影が反転するので捨てる。
		if (ndc.z < 0.0f || ndc.z > 1.0f) return false;

		outNdc.x = ndc.x;
		outNdc.y = ndc.y;
		return true;
	}
	void CollectSubtree(ECS::World& world, ECS::Entity root, std::vector<ECS::Entity>& members)
	{
		members.clear();
		if (!root.IsValid() || !world.IsAlive(root)) return;
		members.push_back(root);

		bool added = true;
		while (added)
		{
			added = false;
			world.View<ECS::TransformComponent>([&](ECS::Entity entity, ECS::TransformComponent& tr)
				{
					if (!tr.hasParent) return;
					if (std::find(members.begin(), members.end(), entity) != members.end()) return;
					if (std::find(members.begin(), members.end(), tr.parent) == members.end()) return;
					members.push_back(entity);
					added = true;
				});
		}
	}
	float Sat01(float v) { return EngineMath::Clamp01Finite(v); }
	namespace
	{
	// 設定の色は見たままの色（sRGB）。2D の描画はリニアで合成するので、描く前に直す。
	// 直さないと全体が白っぽく浅い色になり、金の錠前がクリーム色に見える。
	float SrgbToLinear01(float c)
	{
		c = Sat01(c);
		return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
	}
	}

	DirectX::XMFLOAT4 ToLinear4(const DirectX::XMFLOAT4& c)
	{
		return { SrgbToLinear01(c.x), SrgbToLinear01(c.y), SrgbToLinear01(c.z), c.w };
	}
}
