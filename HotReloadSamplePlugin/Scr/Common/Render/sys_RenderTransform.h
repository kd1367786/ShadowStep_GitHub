#pragma once

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Core/Transform.h"
#include "Framework/Runtime/EditorRuntimeState.h"

#include <DirectXMath.h>
#include <imgui.h>
#include <cstdint>
#include <limits>

// 描画に関わるコンポーネントとシェーダーの定義は .cpp に集約する。
// ヘッダー側は System 自身の型定義・宣言だけを公開する。
class GameObject;
class Camera;

namespace ECS
{
	struct TransformComponent;
	struct cmp_ModelRenderer;
	struct cmp_DeformableModelRenderer;
	struct cmp_TerrainRenderer;
	struct cmp_ModelAura;
	struct cmp_ModelDissolve;
	struct cmp_Polygon3DRenderer;
	// StandardShader のバッチへ描画コールを登録する。
	// StandardShader のパス切り替え（BeginShadow/EndShadow など）は BaseScene が担当する。
	class sys_RenderTransform final : public ISystem
	{
		struct DrawMatrices
		{
			Math::Matrix world = Math::Matrix::Identity;
			Math::Matrix prevWorld = Math::Matrix::Identity;
			bool valid = false;
		};

		struct MotionRenderPolicy
		{
			bool hasVisualMotion = false;
			bool writeVelocity = true;
			bool castShadow = true;
			bool registerDxr = true;
		};

		// Scene JSON復元直後のTerrainは、編集時の段階更新待ちをそのまま持っている。
		// Play最初のPostUpdateだけ同期完了させ、白MaterialのFrameを描画へ渡さない。
		bool m_terrainPlayResourcesPrepared = false;
		bool m_terrainWasPlayMode = false;

		static MotionRenderPolicy ResolveMotionRenderPolicy(World& world, Entity e);

		// 見た目だけの伸び縮み・傾き（cmp_ModelRenderer::m_runtimeVisualPose）。
		// ワールド行列の原点（足元）を中心に、ワールドの向きで掛ける。prevにも前フレームの形を掛けて
		// Motion Vector を正しく出す。
		static void ApplyRuntimeVisualPose(const cmp_ModelRenderer& model, DrawMatrices& draw);

		static void ApplyAmbientVisualFloat(World& world, Entity e, const cmp_ModelRenderer& model, DrawMatrices& draw);

		template<class ShaderT>
		static bool ApplySphereMorphShaderParams(World& world, Entity e, ShaderT& shader);

		static void RefreshTransformWorldForDraw(World& world);

		static bool BuildFaceCameraWorldForDraw(World& world, Entity e, const TransformComponent& tr, const Math::Matrix& baseWorld, Math::Matrix& outWorld);

		static bool HasRootTransformVelocity(const TransformComponent& tr) noexcept;

		static DrawMatrices BuildDrawMatrices(World& world, Entity e, const TransformComponent& tr);

		// これ以上なら全部消えたとみなし、どのパスにも流さない。
		// 影の depth-only Mesh Shader には画素シェーダーが無く clip できないため、消え切った体の影が残るのもここで止める。
		static constexpr float kDissolveFullyHiddenAmount = 0.999f;
		static constexpr float kDissolveMinVisibleAmount = 1.0e-4f;
		// ディゾルブの縁は閾値 -縁の幅 から動き出すので、進行度0.3くらいまでは本体の画素はほとんど欠けない。
		// オーラはこの間に薄めきる。
		static constexpr float kAuraDissolveFadeEndAmount = 0.30f;

		static float ResolveDissolveAmount(World& world, Entity e);

		template<class Renderer>
		static void DrawRenderer(World& world, Entity e, Renderer& mr, TransformComponent& tr, DrawPhase3D pass);


		// モデルの形に沿ったオーラ（cmp_ModelAura）。
		//
		// 本体の描画とは独立させ、Unlitパスで元モデルをもう一度オーラ専用パスへ流す。
		// 独立させているのは、影だけが出るオブジェクト（drawPhaseがShadowのみ）のように
		// 本体をどのビジュアルパスでも描かないモデルにもオーラを出すため。
		template<class Renderer>
		static void DrawAura(World& world, Entity e, cmp_ModelAura& aura, Renderer& mr, TransformComponent& tr);

		// 選択中のオーラを1フレーム分まとめて描く。Unlitパスからだけ呼ぶ。
		static void DrawAllAuras(World& world);

		static void DrawPolygon3DRenderer(World& world, Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr, DrawPhase3D pass);


		template<class Renderer>
		static void DrawSelectedRendererOutline(World& world, Entity e, Renderer& mr, TransformComponent& tr, const DirectX::XMFLOAT4& outlineColor);

		static void DrawSelectedPolygonOutline(World& world, Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr, const DirectX::XMFLOAT4& outlineColor);

		static void QueueSelectedEntityOutlines(World& world);


		struct ViewportRay3D
		{
			DirectX::XMVECTOR origin = DirectX::XMVectorZero();
			DirectX::XMVECTOR direction = DirectX::XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
			bool valid = false;
		};

		struct Pick3DResult
		{
			float distance = std::numeric_limits<float>::max();
			Entity entity{};
			GameObject* gameObject = nullptr;
		};

		static inline bool s_clickSelect3D = true;
		static inline bool s_clickSelectEcs3D = true;
		static inline bool s_clickSelectGameObject3D = true;
		// Right mouse starts editor camera navigation. World picking on the same button used to
		// launch a complete CPU scene raycast whenever camera movement began. Keep it opt-in.
		static inline bool s_rightClickSelect3D = false;
		static inline bool s_clear3DSelectionOnEmptyClick = false;
		static inline float s_modelPickRadiusScale = 1.15f;
		static inline bool s_editorOutlineQueuedThisFrame = false;
		static inline DirectX::XMFLOAT4 s_primaryOutlineColor{ 1.0f, 0.58f, 0.08f, 1.0f };
		static inline DirectX::XMFLOAT4 s_secondaryOutlineColor{ 0.12f, 0.78f, 1.0f, 1.0f };

		// Play中は通常ゲーム側がクリック入力を持つので、エディタ的な選択は抑止する。
		// ただしFreeCamera(F2)がActiveな時だけは、エディタと同じく画面クリックでモデルを選べるようにする。
		// これによりF3で一時停止しながら自由視点でモデルを選び、Inspectorで確認できる。
		static bool EditorViewportPickAllowed();

		static inline bool s_terrainStrokeActive = false;
		static inline Entity s_terrainStrokeEntity{};
		static inline bool s_terrainStrokeHasPreviousPoint = false;
		static inline DirectX::XMFLOAT3 s_terrainStrokePreviousLocal{};

		// Terrain hover is cached independently from selection. The hit is recalculated only
		// when the pointer/camera/terrain actually changes, while the ring itself is drawn
		// every frame so editing feedback never disappears.
		static inline Entity s_terrainHoverEntity{};
		static inline bool s_terrainHoverCacheInitialized = false;
		static inline bool s_terrainHoverValid = false;
		static inline DirectX::XMFLOAT3 s_terrainHoverLocal{};
		static inline ImVec2 s_terrainHoverMouse{
			(std::numeric_limits<float>::max)(),
			(std::numeric_limits<float>::max)() };
		static inline DirectX::XMFLOAT4X4 s_terrainHoverWorld{};
		static inline DirectX::XMFLOAT4X4 s_terrainHoverView{};
		static inline DirectX::XMFLOAT4X4 s_terrainHoverProj{};
		static inline std::uint64_t s_terrainHoverGeometryRevision = 0;
		static inline double s_terrainHoverLastRaycastTime = -1000.0;
		static inline float s_terrainEditorLastCpuMs = 0.0f;
		static inline float s_terrainEditorPeakCpuMs = 0.0f;

		static bool TerrainEditorMatrixChanged(
			const DirectX::XMFLOAT4X4& current,
			const DirectX::XMFLOAT4X4& cached,
			float epsilon);

		static ViewportRay3D BuildViewportRay3D(const EditorRuntimeState::GameViewport& viewport);

		// 地形ローカル空間のレイ (direction は正規化済み)。
		struct TerrainLocalRay
		{
			DirectX::XMFLOAT3 origin{};
			DirectX::XMFLOAT3 direction{};

			DirectX::XMFLOAT3 PointAt(float t) const
			{
				return { origin.x + direction.x * t, origin.y + direction.y * t, origin.z + direction.z * t };
			}
		};

		static bool TransformRayToTerrainLocal(const Math::Matrix& world, const ViewportRay3D& ray, TerrainLocalRay& out);

		// 地形の箱 (高さの範囲 ±0.5) とレイが重なる区間 [tEnter, tExit]。
		static bool ClipRayToTerrainBounds(const cmp_TerrainRenderer& terrain, const TerrainLocalRay& ray, float& tEnter, float& tExit);

		// 区間内を等間隔に進み、地面の上下が入れ替わった所を二分探索で詰める。
		static bool MarchTerrainHeightfield(const cmp_TerrainRenderer& terrain, const TerrainLocalRay& ray,
			float tEnter, float tExit, DirectX::XMFLOAT3& outLocalHit);

		// Near an edge, the mouse ray can leave the height-field while part of the brush
		// still overlaps editable ground. Continue the cursor on the nearest edge height
		// for up to one brush radius instead of hiding the complete preview circle.
		static bool ProjectRayOntoTerrainEdge(const cmp_TerrainRenderer& terrain, const TerrainLocalRay& ray,
			float outsideMarginX, float outsideMarginZ, DirectX::XMFLOAT3& outLocalHit);

		// マウスのレイと地形の高さ場の交点 (地形ローカル座標)。外れても margin 以内なら縁の高さで続ける。
		static bool RaycastTerrainHeightfieldLocal(
			const cmp_TerrainRenderer& terrain,
			const Math::Matrix& world,
			const ViewportRay3D& ray,
			DirectX::XMFLOAT3& outLocalHit,
			float outsideMarginX = 0.0f,
			float outsideMarginZ = 0.0f);

		static void TryPickTerrainHeightfield3D(
			World& world,
			Entity e,
			cmp_TerrainRenderer& terrain,
			TransformComponent& transform,
			const ViewportRay3D& ray,
			Pick3DResult& best);

		static void DrawTerrainBrushPreview(
			const cmp_TerrainRenderer& terrain,
			const DrawMatrices& draw,
			const EditorRuntimeState::GameViewport& viewport,
			const DirectX::XMFLOAT3& localCenter);

		static bool FinishTerrainStroke(World& world);

		// Terrain Brush の1フレーム分。処理時間を Inspector の負荷表示用に記録する。
		static bool UpdateTerrainBrushEditor(World& world);

		static bool UpdateTerrainBrushEditorFrame(World& world);

		// マウス位置の地形ヒットを更新する。マウス・カメラ・地形が変わっていなければ前回の結果を使い、
		// 変わっていても Raycast は間隔を空ける (ストローク中は毎フレーム)。
		static void RefreshTerrainHoverHit(Entity entity, const cmp_TerrainRenderer& terrain, const DrawMatrices& draw,
			const EditorRuntimeState::GameViewport& viewport, const Camera& camera, const Math::Vector3& terrainWorldScale,
			bool cameraNavigation, bool forceRaycast);

		// 今回のブラシ区間の始点。前回点から遠すぎる (Raycast が別の場所へ飛んだ) 時は繋がずに今の点から始める。
		static DirectX::XMFLOAT3 ResolveTerrainStrokeSegmentStart(const cmp_TerrainRenderer& terrain,
			const DirectX::XMFLOAT3& local, const Math::Vector3& terrainWorldScale);

		static bool IntersectRayTriangle3D(const ViewportRay3D& ray,
			DirectX::XMVECTOR v0, DirectX::XMVECTOR v1, DirectX::XMVECTOR v2, float& outDistance);

		static void TryPickModelRenderer3D(World& world, Entity e, cmp_ModelRenderer& mr, TransformComponent& tr,
			const ViewportRay3D& ray, Pick3DResult& best);

		static void TryPickPolygon3D(World& world, Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr,
			const ViewportRay3D& ray, Pick3DResult& best);

		static void TryPickGameObjects3D(const ViewportRay3D& ray, Pick3DResult& best);

		static void UpdateClickSelect3D(World& world);

		static void Draw3DPickerDebugWindow();

	public:
		SystemPhaseMask GetPhaseMask() const override;


		void PostUpdate(World& world, float dt) override;

		void EditorPreview(World& world, float dt) override;

		void PreDraw(World& world) override;

		DrawPhase3D CollectActiveDrawPhases(World& world) override;

		void ExportToEditor(World& world) override;

		void Draw(World& world) override;
	};
}
namespace ECS { using Render_Transform = sys_RenderTransform; }
