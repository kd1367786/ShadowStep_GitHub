#pragma once

// Systemの型と宣言のみを公開する。描画・選択・Gizmoの依存は.cpp側に集約する。
// ヘッダーの自己完結性を維持するため、宣言に必要な型のincludeは残す。
#include "Framework/ECS/ECSWorld.h"
#include "Framework/Core/Transform.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"  // ModelHandle はこの型で定義される
#include "Scr/Common/Render/cmp_ModelBatchPlacement.h"  // ModelBatchPlacement::Chunk
#include "ImGuizmo.h"  // Gizmo操作・座標系の列挙型

#include <DirectXMath.h>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

class ModelData;
class StandardShader;

namespace ECS
{
	struct TransformComponent;
	struct cmp_ModelBatchRenderer;
	struct cmp_DeformableModelBatchRenderer;

	class sys_ModelBatchRenderer final : public ISystem
	{
		static void RefreshTransformWorldForDraw(World& world);

		template<class TBatchRenderer>
		static float CalcBatchCameraDistance(TBatchRenderer& mr, const TransformComponent& tr);

		static bool IsFiniteFloat3(const DirectX::XMFLOAT3& v) noexcept;

		static float CalcWorldMaxScale(const TransformComponent& tr);

		static float CalcMatrixMaxScale(const DirectX::XMMATRIX& w);

		static bool IsHeavyBatch(const ModelBatchPlacement& placement, uint32_t instanceCount) noexcept;

		static uint32_t GetLargestPartIndexCountCached(const ModelData& model);

		static bool IsHeavyBatchWorkload(const ModelBatchPlacement& placement,
			uint32_t instanceCount,
			const ModelData& model) noexcept;

		static bool ShouldUseBatchGuard(const ModelBatchPlacement& placement, uint32_t instanceCount) noexcept;

		static bool ShouldUseBatchGuard(const ModelBatchPlacement& placement,
			uint32_t instanceCount,
			const ModelData& model) noexcept;

		static bool ShouldSkipHeavyPass(const ModelBatchPlacement& placement, uint32_t instanceCount, DrawPhase3D pass);

		static bool ShouldSkipHeavyPass(const ModelBatchPlacement& placement,
			uint32_t instanceCount,
			DrawPhase3D pass,
			const ModelData& model);

		struct BatchCullContext
		{
			float maxRootScale = -1.0f;
			float modelRadius = 1.0f;
			float instanceScale = 1.0f;
			float extraLocalRadius = 0.0f;
			DirectX::XMFLOAT3 cameraPos{ 0.0f, 0.0f, 0.0f };
			float maxDrawDistance = 0.0f;
			bool hasCamera = false;
			bool distanceCulling = false;
			bool valid = false;
		};

		static BatchCullContext BuildBatchCullContext(const TransformComponent& tr,
			const ModelData& model,
			const ModelBatchPlacement& placement,
			float extraLocalRadius);

		static bool IsSphereWithinBatchDistance(const DirectX::XMFLOAT3& worldCenter,
			float worldRadius,
			const BatchCullContext& context);

		static bool IsChunkVisible(const TransformComponent& tr,
			const ModelBatchPlacement::Chunk& chunk,
			const BatchCullContext& context);

		static bool IsChunkVisible(const TransformComponent& tr,
			const ModelBatchPlacement::Chunk& chunk,
			const ModelData& model,
			const ModelBatchPlacement& placement,
			float extraLocalRadius = 0.0f);

		static uint32_t ResolveRuntimeDrawSlice(const ModelData& model, uint32_t configuredMax, bool deformableBatch);

		// 連続した [start, start+count) を貯めておき、途切れた所で1回にまとめて流す。
		struct PendingRange
		{
			uint32_t start = 0;
			uint32_t count = 0;
			bool active = false;

			// 直前の範囲にちょうど続いていれば伸ばす。
			bool TryExtend(uint32_t rangeStart, uint32_t rangeCount);
			void Begin(uint32_t rangeStart, uint32_t rangeCount);
			// 貯めた範囲を流す。submit が false (フレーム予算切れ) を返したら false。
			template<class Submit>
			bool Flush(Submit&& submit);
		};

		// 1回の DrawVisibleChunks で共通の描画状態。範囲を DrawModelInstances へ流し、フレーム予算を減らしていく。
		struct BatchDrawSubmitter
		{
			StandardShader& shader;
			const ModelData& model;
			const TransformComponent& tr;
			const Math::Matrix& prevRoot;
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds;
			const BatchCullContext& cullContext;
			DirectX::XMFLOAT4 drawColor{};
			uint64_t placementRevision = 0;
			uint32_t totalInstances = 0;
			// batchGuard 中だけ、1フレームの描画数 (remainingFrame) と1回の Draw 数 (maxPerDraw) を制限する。
			bool batchGuard = false;
			uint32_t remainingFrame = 0;
			uint32_t maxPerDraw = 0;
			// Instance ごとの World Sphere。nullptr なら Instance 単位のカリングはしない。
			const std::vector<DirectX::XMFLOAT4>* instanceSpheres = nullptr;

			// 範囲をそのまま流す (大きい範囲は maxPerDraw ずつに分ける)。フレーム予算が尽きたら false。
			bool SubmitRange(uint32_t start, uint32_t count);

			bool IsInstanceVisible(uint32_t instanceIndex) const;

			// 範囲内の見える Instance だけを、連続した塊ごとにまとめて流す。フレーム予算が尽きたら false。
			bool DrawRange(uint32_t start, uint32_t count);
		};

		// Frame上限は0が無制限。固まり対策の主軸は「総数を削る」ではなく、
		// 1回のDrawを小さくし、Editorでは必要に応じてプレビュー数だけ抑える。
		template<class TBatchRenderer>
		static void ResolveBatchDrawBudget(const TBatchRenderer& mr, const ModelData& model, uint32_t totalInstances,
			uint32_t& outRemainingFrame, uint32_t& outMaxPerDraw);

		// Instance ごとのカリング用 World Sphere。配置/root が変わった時だけ作り直す。
		// Shadow/Litなど各passで local * root / scale / center transform を繰り返さず、
		// 同じ保守的sphereを使って可視判定だけをやり直す。
		static const std::vector<DirectX::XMFLOAT4>& GetInstanceCullSpheres(
			const std::vector<DirectX::XMFLOAT4X4>& localWorlds,
			const ModelData& model,
			uint32_t totalInstances,
			const TransformComponent& tr,
			const BatchCullContext& cullContext,
			uint64_t placementRevision);

		template<class TBatchRenderer>
		static void DrawVisibleChunks(TBatchRenderer& mr,
			const TransformComponent& tr,
			const ModelData& model,
			const DirectX::XMFLOAT4& drawColor,
			float extraLocalRadius = 0.0f);

		static std::shared_ptr<ModelData> ResolveModelData(const cmp_ModelRenderer::ModelHandle& handle);

		static void UpdateModelWorkVariant(cmp_ModelRenderer::ModelHandle& handle, float dt);

		static bool IsHeavyDeformableBatch(const cmp_DeformableModelBatchRenderer& mr);

		static float ResolveDeformUpdateDt(Entity e, cmp_DeformableModelBatchRenderer& mr, float dt);

		static void UpdateNormalBatch(World& world, float dt);

		static void UpdateDeformableBatch(World& world, float dt, bool editorPreview);

		static bool HasRootTransformVelocity(const TransformComponent& tr) noexcept;

		static bool ShouldDrawBatch(const cmp_ModelRenderer& mr, const ModelBatchPlacement& batch, DrawPhase3D pass);

		static void DrawNormalBatch(World& world, DrawPhase3D pass);

		static void DrawDeformableBatch(World& world, DrawPhase3D pass);


		struct BatchRay
		{
			DirectX::XMVECTOR origin = DirectX::XMVectorZero();
			DirectX::XMVECTOR direction = DirectX::XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f);
			bool valid = false;
		};

		struct BatchPickResult
		{
			float distance = std::numeric_limits<float>::max();
			Entity entity{};
			uint32_t instanceIndex = 0;
			bool deformable = false;
		};

		struct BatchGizmoEditState
		{
			bool active = false;
			Entity entity{};
		};

		static inline bool s_batchInstancePickEnabled = true;
		// Right mouse is reserved for editor camera navigation. Enabling batch picking on it
		// can scan thousands of instances at the start of every camera drag.
		static inline bool s_batchRightClickPickEnabled = false;
		static inline bool s_batchInstanceGizmoEnabled = true;
		static inline float s_batchPickRadiusScale = 1.15f;
		static inline ImGuizmo::OPERATION s_batchGizmoOperation = ImGuizmo::TRANSLATE;
		static inline ImGuizmo::MODE s_batchGizmoMode = ImGuizmo::WORLD;
		static inline bool s_batchGizmoUseSnap = true;
		static inline float s_batchSnapTranslation[3] = { 1.0f, 1.0f, 1.0f };
		static inline float s_batchSnapRotation[3] = { 15.0f, 15.0f, 15.0f };
		static inline float s_batchSnapScale[3] = { 0.1f, 0.1f, 0.1f };
		static BatchGizmoEditState s_batchGizmoUndo;
		static inline std::string s_batchEditStatus;

		static void CopyMatrixToFloatArray(const Math::Matrix& m, float out[16]);

		static Math::Matrix MatrixFromFloatArray(const float in[16]);

		static float MaxWorldScaleFromMatrix(const Math::Matrix& world);

		static float MaxLocalScaleFromXMFLOAT4X4(const DirectX::XMFLOAT4X4& m);

		static BatchRay BuildBatchRay(const EditorRuntimeState::GameViewport& viewport);

		static bool IntersectRaySphere(const BatchRay& ray, DirectX::XMVECTOR center, float radius, float& outDistance);

		struct BatchModelPickBounds
		{
			DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
			float radius = 0.0f;
			bool valid = false;
		};

		static BatchModelPickBounds BuildBatchModelPickBounds(const ModelData& model);

		static Math::Vector3 QuaternionToEulerRadians(const Math::Quaternion& q);

		template<class TBatchRenderer>
		static bool SelectBatchInstance(World& world, Entity e, TBatchRenderer& mr, uint32_t index);

		template<class TBatchRenderer>
		static void TryPickBatchRenderer(World& world, Entity e, TBatchRenderer& mr, TransformComponent& tr,
			const BatchRay& ray, BatchPickResult& best, bool deformable);

		static void UpdateBatchInstanceClickPick(World& world);

		template<class TBatchRenderer>
		static bool DeleteBatchInstanceFromRenderer(TBatchRenderer& mr, int instanceIndex);

		static bool DeleteSelectedBatchInstance(World& world, Entity e, int instanceIndex);

		static void BeginBatchGizmoUndoIfNeeded(Entity e);

		static void CommitBatchGizmoUndoIfFinished();

		template<class TBatchRenderer>
		static bool ResolveSelectedBatch(World& world, Entity e, TBatchRenderer*& outRenderer, TransformComponent*& outTransform, uint32_t& outIndex);

		static bool BuildSelectedBatchInstanceWorld(World& world, Entity e, Math::Matrix& outWorld, bool& outDeformable);

		static bool ApplyWorldToBatchInstance(World& world, Entity e, const Math::Matrix& desiredWorld);

		static void ApplyBatchGizmoShortcuts();

		static void DrawBatchInstanceGizmo(World& world);

		static void DrawBatchInstanceDebugWindow(World& world);

		static void ExportBatchInstanceEditor(World& world);

	public:
		SystemPhaseMask GetPhaseMask() const override;

		void Update(World& world, float dt) override;

		void EditorPreview(World& world, float dt) override;

		void ExportToEditor(World& world) override;

		DrawPhase3D CollectActiveDrawPhases(World& world) override;

		void Draw(World& world) override;
	};
}
namespace ECS { using ModelBatchRendererSystemDX12 = sys_ModelBatchRenderer; }
