#pragma once
#include <cstdint>
#include "Editor/BaseEditor/BaseEditor.h"

class Texture;
struct ImDrawList;
struct ImGuiWindow;

class ENGINECORE_API GameScreen : public BaseEditor
{
public:
	struct ViewportRect
	{
		float x = 0.0f;
		float y = 0.0f;
		float width = 0.0f;
		float height = 0.0f;
		bool valid = false;
		bool hovered = false;
		bool focused = false;

		// Game ウィンドウの ImGui 描画先。
		// ImGuizmo は、このウィンドウを入力判定対象にしないと
		// Game 画面が ImGui::Image の場合に表示だけされて操作できない。
		ImDrawList* drawList = nullptr;
		ImGuiWindow* window = nullptr;

		// drawList/window は ImGui の同一フレーム内でのみ安全に使える。
		// 座標情報は当たり判定に使い回してよいが、描画先だけは frameCount で判定する。
		int frameCount = -1;
	};

	GameScreen() = default;
	~GameScreen() override = default;

	void Init() override;
	void DrawUI() override;

	// ImGui ビューポートに表示するレンダーターゲットを渡す。
	// このクラスはテクスチャを所有しないため、呼び出し側で寿命を管理する。
	void SetViewTexture(Texture* texture, uint32_t width, uint32_t height, bool flipY = false);

	// Game ウィンドウ内に実際に描画されたゲーム画面の矩形。
	// ImGuizmo はこの矩形を使うことで、ドッキング中でもズレずに操作できる。
	const ViewportRect& GetViewportRect() const { return m_viewportRect; }

	// 右クリック対象の選択確定後、次のGameウィンドウ描画でメニューを開く。
	void RequestObjectContextPopup(float screenX, float screenY)
	{
		m_objectContextPopupX = screenX;
		m_objectContextPopupY = screenY;
		m_openObjectContextPopup = true;
	}

	// 座標として使えるか。2D当たり判定/ノードの入力判定はこちらを見る。
	// ここにImGuiフレーム判定を入れると、Update中のノード判定が無効化される。
	bool HasValidViewport() const { return m_viewportRect.valid && m_viewportRect.width > 1.0f && m_viewportRect.height > 1.0f; }

	// drawListへ実際に描画してよいか。ImDrawList* はフレームをまたいで使えない。
	bool HasCurrentFrameDrawTarget() const;

private:
	// DrawUI の段階。
	void DrawViewImage();
	void AcceptAssetDrop();
	void DrawObjectContextPopup();
	Texture* m_texture = nullptr;
	uint32_t  m_width = 0;
	uint32_t  m_height = 0;
	bool      m_flipY = false;

	// Asset Browser から Game 画面へ Drop したフレームは Drag Source 側に
	// ImGui のキーボードフォーカスが残ることがある。次フレームでも
	// Game へフォーカスを戻し、生成直後の Delete を確実に受け取る。
	bool m_focusViewportAfterAssetDrop = false;
	bool m_openObjectContextPopup = false;
	float m_objectContextPopupX = 0.0f;
	float m_objectContextPopupY = 0.0f;

	ViewportRect m_viewportRect{};
};
