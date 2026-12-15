#pragma once

// ステージセレクトで共有するビューポート・座標変換・色変換などの補助。

#include "framework.h"
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include <filesystem>
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/NodeGraph/NodeGraphSignalRegistry.h"
#include "Framework/Input/Key.h"
#include "Framework/Camera/Camera.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Data/CsvDatabase.h"
#include "Framework/Scene/BaseScene.h"
#include "Framework/Scene/SceneManager.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Framework/Shader/ShaderManager.h"
#include "Framework/Core/AssetsDX12.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"
#include "Scr/Game/StageSelect/StageSelectSignals.h"

namespace StageSelectRuntime
{
	struct CarouselViewport
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		ImDrawList* drawList = nullptr;
		bool valid = false;
	};


	bool ShouldRunGameSimulationSafe();


	CarouselViewport ResolveViewport();


	float ResolveUiScale(const CarouselViewport& viewport);


	ECS::Entity ResolveNamedEntity(ECS::World& world, ECS::Entity self, const std::string& name);


	void DrawEntityNameSelector(Debug::NodeGraph::FunctionContext& context, std::string& value, const char* label);


	// ワールド座標を正規化デバイス座標へ落とす。
	// Sprite2Dは「画面中心が原点・1単位=1レンダーターゲットpx」なので、
	// NDCへ落としておけばレンダーターゲットの半分を掛けるだけで2D座標になる。
	// ImGuiのビューポートを経由しないため、Game画面の表示倍率にも影響されない。
	bool ProjectToNdc(const Math::Vector3& worldPos, ImVec2& outNdc);


	// グループEntityは自分では描かないので、子孫をまとめて扱えるように集める。
	// 親子関係はTransformComponent.parentにしか無いため、増えなくなるまで走査を繰り返す。
	void CollectSubtree(ECS::World& world, ECS::Entity root, std::vector<ECS::Entity>& members);


	float Sat01(float v);


	DirectX::XMFLOAT4 ToLinear4(const DirectX::XMFLOAT4& c);


	// 選択中の水晶の、Sprite2Dキャンバス上の中心と半径（定義は水晶玉の節）。
	// 鎖と錠前を水晶に巻き付けて描くのに使う。水晶を描いていない時は valid=false。
	struct CrystalCanvasAnchor
	{
		float x = 0.0f;
		float y = 0.0f;
		float radius = 0.0f;
		bool valid = false;
	};

}
