#include "GameScreen.h"
#include "Framework/Runtime/EditorRuntimeState.h"

#include "imgui_internal.h"
#include "Editor/AssetBrowser/AssetBrowserEditor.h"
#include "Editor/ImGuiManager.h"
#include "Editor/Selection/EditorSelection.h"
#include "Editor/ObjectTree/ECSObjectTree/ECSObjectTree.h"
#include "Editor/ObjectTree/GameobjectTree/GameObjectTree.h"

namespace
{
	constexpr float kMinimumDrawSize = 1.0f;
	constexpr float kCenterOffsetScale = 0.5f;
}

void GameScreen::Init()
{
	// ここでは処理しない。
}

void GameScreen::SetViewTexture(Texture* texture, uint32_t width, uint32_t height, bool flipY)
{
	m_texture = texture;
	m_width = width;
	m_height = height;
	m_flipY = flipY;
}

void GameScreen::DrawUI()
{
	m_viewportRect = {};
	ImGui::Begin("ゲーム###Game");

	// Drag&Drop の Delivery フレームでは Asset Browser 側の ActiveId / Focus が
	// まだ残ることがある。Drop の次フレームでも Game を明示的に Focus して、
	// 生成した Entity を選択したまま Delete ショートカットを受け取れるようにする。
	if (m_focusViewportAfterAssetDrop)
	{
		ImGui::SetWindowFocus();
		m_focusViewportAfterAssetDrop = false;
	}

	if (!m_texture || m_width == 0 || m_height == 0)
	{
		ImGui::TextUnformatted("表示用テクスチャが設定されていません。");
	}
	else if (m_texture->GetSrvGpuHandle().ptr == 0)
	{
		ImGui::TextUnformatted("テクスチャ SRV が無効です。");
	}
	else
	{
		DrawViewImage();
		AcceptAssetDrop();
		DrawObjectContextPopup();
	}
	ImGui::End();

	// 基盤/Runtime側 (Scene 遷移の演出・2D UI の当たり判定など) が Game 画面を使えるよう、矩形を公開する。
	// 画像を描けなかったフレームも無効な矩形として公開し、古い矩形が残らないようにする。
	EditorRuntimeState::GameViewport published{};
	published.x = m_viewportRect.x;
	published.y = m_viewportRect.y;
	published.width = m_viewportRect.width;
	published.height = m_viewportRect.height;
	published.valid = m_viewportRect.valid;
	published.hovered = m_viewportRect.hovered;
	published.focused = m_viewportRect.focused;
	published.drawList = m_viewportRect.drawList;
	published.window = m_viewportRect.window;
	published.imguiFrame = m_viewportRect.frameCount;
	EditorRuntimeState::PublishGameViewport(published);
}

// 描画結果をアスペクト比を保って中央に表示し、その矩形を入力判定・他の描画用に記録する。
void GameScreen::DrawViewImage()
{
	const ImVec2 avail = ImGui::GetContentRegionAvail();
	const float texW = (float)m_width;
	const float texH = (float)m_height;
	const float aspect = (texH > 0.0f) ? (texW / texH) : 1.0f;
	float drawW = avail.x;
	float drawH = drawW / aspect;
	if (drawH > avail.y)
	{
		drawH = avail.y;
		drawW = drawH * aspect;
	}
	drawW = std::max(kMinimumDrawSize, drawW);
	drawH = std::max(kMinimumDrawSize, drawH);

	// 余白がある場合は中央寄せにする。
	const float offX = std::max(0.0f, (avail.x - drawW) * kCenterOffsetScale);
	const float offY = std::max(0.0f, (avail.y - drawH) * kCenterOffsetScale);
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offX);
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + offY);

	const ImVec2 imagePos = ImGui::GetCursorScreenPos();
	const ImTextureID textureId = (ImTextureID)m_texture->GetSrvGpuHandle().ptr;
	if (m_flipY) ImGui::Image(textureId, ImVec2(drawW, drawH), ImVec2(0, 1), ImVec2(1, 0));
	else ImGui::Image(textureId, ImVec2(drawW, drawH));
	const ImVec2 imageMax(imagePos.x + drawW, imagePos.y + drawH);

	m_viewportRect.x = imagePos.x;
	m_viewportRect.y = imagePos.y;
	m_viewportRect.width = drawW;
	m_viewportRect.height = drawH;
	m_viewportRect.valid = true;
	m_viewportRect.drawList = ImGui::GetWindowDrawList();
	m_viewportRect.window = ImGui::GetCurrentWindow();
	m_viewportRect.frameCount = ImGui::GetFrameCount();
	m_viewportRect.hovered =
		ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_AllowWhenBlockedByPopup) ||
		ImGui::IsMouseHoveringRect(imagePos, imageMax, false);
	m_viewportRect.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

}

// Asset Browser からのドラッグを Game 画面上で受ける。
// ImGui::Image の直後に DragDropTarget を置くことで、表示上の画像矩形と
// ドロップ判定の範囲が一致する。
void GameScreen::AcceptAssetDrop()
{
	const auto drop = AssetBrowserEditor::AcceptDropOnGameViewport(m_viewportRect.x, m_viewportRect.y, m_viewportRect.width, m_viewportRect.height);
	if (drop.created)
	{
		// CreateModelEntity / CreateTexture* / CreateEcsObjectFromJson はここへ来る前に
		// EditorSelection::SelectEcs() 済み。選択を作り直すのではなく、
		// Delete が参照する Game viewport focus だけを確実に引き継ぐ。
		ImGui::SetWindowFocus();
		m_viewportRect.focused = true;
		m_focusViewportAfterAssetDrop = true;
	}
	if (drop.accepted && !drop.message.empty()) ImGui::SetTooltip("%s", drop.message.c_str());
}

// 右クリックの当たり判定は全3D/2D描画Systemから候補を集めた後に確定するため、
// 選択確定フレームの次のGameウィンドウ描画でPopupを開く。
void GameScreen::DrawObjectContextPopup()
{
	if (m_openObjectContextPopup)
	{
		ImGui::OpenPopup("##game_view_object_context");
		ImGui::SetNextWindowPos(ImVec2(m_objectContextPopupX, m_objectContextPopupY), ImGuiCond_Appearing);
		m_openObjectContextPopup = false;
	}
	if (!ImGui::BeginPopup("##game_view_object_context")) return;

	switch (EditorSelection::GetKind())
	{
	case EditorSelection::Kind::ECS:
		if (auto tree = ImGuiManager::Instance().GetEditor<ECSObjectTree>()) tree->DrawContextMenuContents(EditorSelection::GetEcs());
		else ImGui::TextDisabled("ECSオブジェクトツリーを利用できません。");
		break;
	case EditorSelection::Kind::GameObject:
		if (auto tree = ImGuiManager::Instance().GetEditor<GameObjectTree>()) tree->DrawContextMenuContents(EditorSelection::GetGameObject());
		else ImGui::TextDisabled("GameObjectツリーを利用できません。");
		break;
	case EditorSelection::Kind::ECSBatchInstance:
		ImGui::Text("バッチインスタンス: %d", EditorSelection::GetEcsBatchInstanceIndex());
		if (ImGui::MenuItem("インスタンスを削除###Delete Instance")) EditorSelection::DeleteSelectedEcsBatchInstance(SceneManager::Instance().GetCurrentScene());
		if (ImGui::MenuItem("バッチEntityを選択###Select Batch Entity")) EditorSelection::SelectEcs(EditorSelection::GetEcs());
		break;
	default:
		ImGui::TextDisabled("オブジェクトが選択されていません。");
		break;
	}
	ImGui::EndPopup();
}


bool GameScreen::HasCurrentFrameDrawTarget() const
{
	if (!HasValidViewport()) return false;
	if (!m_viewportRect.drawList) return false;
	if (!ImGui::GetCurrentContext()) return false;

	// GameScreen::DrawUI() が呼ばれていないフレームでは、
	// m_viewportRect.drawList は前フレーム以前の ImDrawList* のままになる。
	// その状態で PushClipRect/AddLine すると curr_cmd が壊れてクラッシュする。
	return m_viewportRect.frameCount == ImGui::GetFrameCount();
}
