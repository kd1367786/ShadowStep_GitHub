#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

class ModelData;

namespace ECS
{
	struct cmp_Collider;
	struct cmp_ModelRenderer;

	// cmp_TimePhasePlatform を、時間操作の状態に合わせて出し入れする。
	//
	// 自動の巻き戻し中は ECS の Update は止まるが Player は動けるので、
	// RunsDuringTimeRewind / RunsDuringTimePause を true にして、その間も足場を出し入れする。
	// installer order は TransformHierarchySystem(0) より前。同じフレームの sys_Player が新しい当たり判定を見る。
	class sys_TimePhasePlatform final : public ISystem
	{
	public:
		bool RunsDuringTimePause() const override { return true; }
		bool RunsDuringTimeRewind() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override
		{
			// PreUpdate: Play中の出し入れ。
			// EditorPreview: Play終了後に置いた状態（Collider・モデル）へ戻す。Inspector で替えたモデルの反映。
			return PhaseBit(SystemPhase::PreUpdate) | PhaseBit(SystemPhase::EditorPreview);
		}

		void PreUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;

	private:
		struct Runtime
		{
			Entity owner{};
			bool colliderEnabled = true;
			std::string originalModelPath;
			bool rendererEnabled = true;
			// 置いた時の描画フラグ。影のビット（Shadow）が付いた足場は、実体の間だけ影を落とす
			// （枠の間に細い影を落とすと、ソーラー装置などの判定がちらつくため）。
			DrawPhase3D originalDrawPhase = DrawPhase3D::None;
			bool castsShadowWhenSolid = false;
			// 実体・枠のモデルを握っておく（差し替えの瞬間に読み込み待ちにならないように）。
			std::shared_ptr<ModelData> solidModel;
			std::shared_ptr<ModelData> frameModel;
			bool showingSolid = false;

			// 標準の実体モデルなら、矢印なしの本体（Base）と中央の矢印（Arrow）に分けて描く。
			// 矢印は Play 中だけ作る子 Entity。見る人へ向けて回すのはこれだけで、本体は置いた向きのまま。
			bool splitArrow = false;
			std::string baseModelPath;
			std::string arrowModelPath;
			std::shared_ptr<ModelData> baseModel;
			std::shared_ptr<ModelData> arrowModel;
			Entity arrowEntity{};
			// 今の実体のモデルを、分けた形（Base）で出しているか。
			bool shownSplit = false;
		};

		void InitializePlatformRuntime(Entity entity, cmp_TimePhasePlatform& platform, Runtime& rt, cmp_Collider* collider, cmp_ModelRenderer* renderer);
		void UpdatePlatformVisual(World& world, const cmp_TimePhasePlatform& platform, Runtime& rt, cmp_ModelRenderer& renderer, bool phaseActive);
		// 矢印の子 Entity を作る。作れなければ分けずに描く（splitArrow = false のまま）。
		static void CreateArrowEntity(World& world, Entity owner, Runtime& rt, const cmp_ModelRenderer& renderer);
		// owner の子として作った矢印だけを消す（別の Entity を消さないよう確かめる）。
		static void DestroyArrowEntity(World& world, Entity owner, Entity arrow);
		// 矢印の子 Entity の作成・削除は、足場の View を回し終えてから行う
		// （View の最中に TransformComponent を足し引きすると、走査中の配列が動くため）。
		void FlushArrowRequests(World& world);
		// 足場が消えた（シーンの読み直し・削除）控えを片付ける。
		void DestroyStaleRuntimes(World& world);

		std::vector<Entity> m_pendingArrowCreate;
		std::vector<std::pair<Entity, Entity>> m_pendingArrowDestroy; // (owner, arrow)
		std::unordered_map<uint32_t, Runtime> m_runtime;
		float m_time = 0.0f;
	};
}

void Register_sys_TimePhasePlatform(HotReload::HostContext& host, HotReload::SceneContext& scene);
