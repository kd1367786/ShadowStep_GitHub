#include "Pch.h"
#include "Scr/Game/Gimmick/sys_KeyChain.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

#include "Scr/Game/Gimmick/ChainUnlockZoneLogic.h"
#include "Scr/Game/Gimmick/KeyChainShared.h"
#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Render/cmp_ModelAura.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Debug/CpuScopeProfiler.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Game/Presentation/GameSe.h"

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	KeyItemPickedUp, cmp_KeyItem, "KeyItem.PickedUp", "鍵を拾った", "Key Item",
	"プレイヤーが鍵に触れて持ち上げた瞬間に発火します。SEやUIの表示をつなぎます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	KeyItemDropped, cmp_KeyItem, "KeyItem.Dropped", "鍵を置いた", "Key Item",
	"鍵を手放した瞬間に発火します。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	KeyItemUsed, cmp_KeyItem, "KeyItem.Used", "鍵を使った", "Key Item",
	"鎖を外すのに使われた瞬間に発火します。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	ChainLockUnlocked, cmp_ChainLock, "ChainLock.Unlocked", "鎖が外れた", "Chain Lock",
	"鎖が外れた瞬間に発火します。Move To End へつなぐと、そのまま扉が開きます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	ChainLockOpened, cmp_ChainLock, "ChainLock.Opened", "鎖が消えて扉が開いた", "Chain Lock",
	"鎖の解除演出が終わり、通せんぼが外れて扉が動き出した瞬間に発火します。開く時の音・エフェクトをつなぎます。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	ChainLockLocked, cmp_ChainLock, "ChainLock.Locked", "鎖を掛け直した", "Chain Lock",
	"鎖が掛かり直した瞬間に発火します。")

NODEGRAPH_DEFINE_COMPONENT_SIGNAL_KEY(
	ChainLockPlayerNear, cmp_ChainLock, "ChainLock.PlayerNear", "鎖にプレイヤーが近づいた", "Chain Lock",
	"解除距離の中へプレイヤーが入った瞬間に発火します。鍵が足りない時のヒント表示に使えます。")

namespace
{
	using KeyChainShared::PlayerRef;
	using KeyChainShared::WorldPositionOf;
	using KeyChainShared::DistanceSq;
	using KeyChainShared::ClosestPointOnChainBox;
	using KeyChainShared::FindBestHeldKey;
	using KeyChainShared::PlayCuesUnlessNodeHandles;
	using KeyChainShared::CollectPlayers;

	// 追従の通過点を積む最小間隔。細かすぎると軌跡が短くなり、
	// 粗すぎると角が丸まる。
	constexpr float kTrailMinStep = 0.12f;
	// 鍵が足りないまま近づいた時に鎖を揺らす秒数と揺れ幅。
	constexpr float kShakeSeconds = cmp_ChainLock::kKeyMissingShakeSeconds;
	constexpr float kShakeMeters = 0.07f;
	constexpr float kShakeHz = 22.0f;
	// 吸い込まれる鍵が的へ寄る速さ。
	constexpr float kAbsorbSmoothing = 8.0f;
	// 吸い込まれる間の回転。置いてある時よりはっきり速くする。
	constexpr float kAbsorbSpinDegreesPerSecond = 720.0f;

	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return false;
		}
	}

	float ClampDelta(float dt)
	{
		if (!std::isfinite(dt)) return 0.0f;
		return std::clamp(dt, 0.0f, GameUpdateLimits::kMaxDeltaSeconds);
	}

	// ワールド座標を、この Entity のローカル位置へ戻す。
	// 親付きの鍵でも正しい位置に置けるようにするため、親の world の逆行列を通す。
	DirectX::XMFLOAT3 WorldToLocalPosition(ECS::World& world, ECS::Entity entity,
		const ECS::TransformComponent& transform, const DirectX::XMFLOAT3& worldPosition)
	{
		if (!transform.hasParent || !transform.parent.IsValid() || !world.IsAlive(transform.parent))
		{
			return worldPosition;
		}

		const Math::Matrix parentWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, transform.parent);
		const DirectX::XMMATRIX inv = DirectX::XMMatrixInverse(nullptr, static_cast<DirectX::XMMATRIX>(parentWorld));
		const DirectX::XMVECTOR v = DirectX::XMVector3Transform(
			DirectX::XMVectorSet(worldPosition.x, worldPosition.y, worldPosition.z, 1.0f), inv);
		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, v);
		return out;
	}

	// 行列モードを崩さずに書き換える。回して置いた物の姿勢を壊さないため。
	void ApplyLocalPosition(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& localPosition)
	{
		transform.transform.SetLocalPositionPreservingMatrix(
			Math::Vector3(localPosition.x, localPosition.y, localPosition.z));
		transform.world = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
		transform.dirty = true;
	}

	void ApplyLocalScale(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& localScale)
	{
		// 0にすると行列モードで軸の向きが分からなくなる。見えない大きさで止める。
		constexpr float kMinScale = 0.02f;
		transform.transform.SetLocalScalePreservingMatrix(Math::Vector3(
			(std::max)(localScale.x, kMinScale),
			(std::max)(localScale.y, kMinScale),
			(std::max)(localScale.z, kMinScale)));
		transform.world = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
		transform.dirty = true;
	}

	// 鍵の見た目を消す / 戻す。使い終わった鍵がその場に浮いたまま残らないようにする。
	void SetKeyModelVisible(ECS::World& world, ECS::Entity entity, bool visible)
	{
		if (auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity)) renderer->enabled = visible;
	}

	// 置かれていた場所・大きさ・見た目へ戻す。Respawn と Play 終了の両方から使う。
	void RestoreKeyToStart(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key,
		ECS::TransformComponent& transform)
	{
		ApplyLocalScale(world, entity, transform, key.m_runtimeBaseScale);
		ApplyLocalPosition(world, entity, transform, key.m_runtimeStartPosition);
		SetKeyModelVisible(world, entity, true);
		key.m_runtimeModelHidden = false;
		key.m_runtimeUseTimer = 0.0f;
		key.m_runtimeHasUseTarget = false;
	}

	// 「外れたら対象の当たり判定も切る」で切った Collider を戻す。
	// 戻さないと、Editorで一度Playしただけで壁がすり抜けたままになる。
	void SetTargetColliderEnabled(ECS::World& world, ECS::Entity entity, bool enabled)
	{
		auto* collider = world.Get<ECS::cmp_Collider>(entity);
		if (!collider || collider->enabled == enabled) return;
		// version は上げない。上げると「設定が変わった」扱いになって
		// Static Mesh Collider の再構築が即座に走る。enabled の切り替えは
		// sys_PhysicsCollider が自分で見ているので、これだけで足りる。
		collider->enabled = enabled;
	}

	// 施錠中だけオーラを光らせる。外れたら普通のオブジェクトへ戻す。
	void SetTargetAuraEnabled(ECS::World& world, ECS::Entity entity, bool enabled)
	{
		if (auto* aura = world.Get<ECS::cmp_ModelAura>(entity)) aura->enabled = enabled;
	}

	// 拾った順番を振る通し番号。同じプレイヤーが持つ鍵の並び順に使う。
	uint64_t g_keyPickupCounter = 0;

	// 鍵の色を、同じ Entity のオーラ（と指定があればモデル）へ反映する。
	// 同じ Id の鍵と鎖を同じ色にして、どの鍵でどの鎖が開くかを見て分かるようにする。
	void ApplyKeyColor(ECS::World& world, ECS::Entity entity, const cmp_KeyItem& key)
	{
		if (!key.m_applyKeyColor) return;
		const DirectX::XMFLOAT4& c = key.m_keyColor;
		if (auto* aura = world.Get<ECS::cmp_ModelAura>(entity))
		{
			// プリセットのままだと色が使われないので、見た目を上書きする側へ切り替える。
			aura->overrideLook = true;
			aura->look.color = DirectX::XMFLOAT3(c.x, c.y, c.z);
		}
		if (key.m_tintModel)
		{
			if (auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity))
			{
				renderer->color = DirectX::XMFLOAT4(c.x, c.y, c.z, renderer->color.w);
			}
		}
	}

	// 「鍵の色に合わせる」鎖へ、同じ Id の鍵の色を渡す。
	void ResolveChainKeyColors(ECS::World& world)
	{
		struct KeyColor
		{
			const std::string* id;
			DirectX::XMFLOAT3 color;
		};
		std::vector<KeyColor> colors;
		world.ViewAll<cmp_KeyItem>(
			[&](ECS::Entity, cmp_KeyItem& key)
			{
				if (!key.m_applyKeyColor || key.m_keyId.empty()) return;
				colors.push_back({ &key.m_keyId,
					DirectX::XMFLOAT3(key.m_keyColor.x, key.m_keyColor.y, key.m_keyColor.z) });
			});

		world.ViewAll<cmp_ChainLock>(
			[&](ECS::Entity, cmp_ChainLock& chain)
			{
				chain.m_runtimeHasKeyColor = false;
				if (!chain.m_useKeyColor || chain.m_requiredKeyId.empty()) return;
				for (const KeyColor& kc : colors)
				{
					if (*kc.id != chain.m_requiredKeyId) continue;
					chain.m_runtimeHasKeyColor = true;
					chain.m_runtimeKeyColor = kc.color;
					break;
				}
			});
	}

	// 同じプレイヤーが持つ鍵に、拾った順で列の番号を振る。
	// 番号が無いと全部の鍵が同じ点へ寄って1本に重なって見える。
	void AssignKeyQueue(ECS::World& world)
	{
		struct HeldKey
		{
			cmp_KeyItem* key;
			ECS::Entity holder;
			uint64_t order;
		};
		std::vector<HeldKey> held;
		world.View<cmp_KeyItem>(
			[&](ECS::Entity, cmp_KeyItem& key)
			{
				if (key.IsHeld()) held.push_back({ &key, key.m_runtimeHolder, key.m_runtimePickupOrder });
			});
		for (HeldKey& a : held)
		{
			int index = 0;
			for (const HeldKey& b : held)
			{
				if (b.key != a.key && b.holder == a.holder && b.order < a.order) ++index;
			}
			a.key->m_runtimeQueueIndex = index;
		}
	}

	// 後から拾った鍵へ、同じプレイヤーが先に持っていた鍵の通過点を写す。
	// 拾った直後は通過点が無いので、写さないと列の後ろへ回れずその場に取り残される。
	void InheritTrailFromHeldKey(ECS::World& world, cmp_KeyItem& picked, ECS::Entity holder)
	{
		const cmp_KeyItem* source = nullptr;
		world.View<cmp_KeyItem>(
			[&](ECS::Entity, cmp_KeyItem& other)
			{
				if (&other == &picked || !other.IsHeld() || other.m_runtimeHolder != holder) return;
				if (!source || other.m_runtimeTrailCount > source->m_runtimeTrailCount) source = &other;
			});
		if (!source) return;
		picked.m_runtimeTrail = source->m_runtimeTrail;
		picked.m_runtimeTrailCount = source->m_runtimeTrailCount;
		picked.m_runtimeTrailHead = source->m_runtimeTrailHead;
	}

	// 行列から各軸のスケールを取り出す。
	DirectX::XMFLOAT3 ExtractScale(const Math::Matrix& m)
	{
		auto axisLength = [](float x, float y, float z)
		{
			const float length = std::sqrt(x * x + y * y + z * z);
			return std::isfinite(length) ? length : 1.0f;
		};
		return DirectX::XMFLOAT3(
			axisLength(m._11, m._12, m._13),
			axisLength(m._21, m._22, m._23),
			axisLength(m._31, m._32, m._33));
	}

	// 鎖の箱の大きさを、同じEntityのモデルの境界から決める。
	void ResolveChainBox(ECS::World& world, ECS::Entity entity, cmp_ChainLock& chain)
	{
		DirectX::XMFLOAT3 half = chain.m_manualHalfExtents;
		DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };

		// タイル数を実寸で決めるため、ワールドスケールを覚えておく。
		if (const auto* transform = world.Get<ECS::TransformComponent>(entity))
		{
			chain.m_runtimeWorldScale = ExtractScale(transform->world);
		}

		if (chain.m_autoFitFromModel)
		{
			if (const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity))
			{
				if (auto data = renderer->GetModelDataShared(); data && data->HasBounds())
				{
					DirectX::XMFLOAT3 extents = data->GetBoundsExtents();

					// AABBの半サイズが取れないモデルは境界球で代用する。
					// ここで諦めて最小サイズにすると、12mの壁が30cmの箱になって
					// 「鎖が見えない・壁の真ん中まで行かないと外せない」になる。
					const float longest = (std::max)((std::max)(extents.x, extents.y), extents.z);
					if (longest <= 1.0e-3f)
					{
						const float radius = (std::max)(data->GetBoundsRadius(), 0.02f);
						extents = DirectX::XMFLOAT3(radius, radius, radius);
					}

					// AABBが潰れているモデル（板ポリなど）でも面が消えないよう下限を入れる。
					half = DirectX::XMFLOAT3(
						(std::max)(extents.x, 0.02f) + chain.m_padding,
						(std::max)(extents.y, 0.02f) + chain.m_padding,
						(std::max)(extents.z, 0.02f) + chain.m_padding);
					center = data->GetBoundsCenter();
				}
			}
		}

		center.x += chain.m_centerOffset.x;
		center.y += chain.m_centerOffset.y;
		center.z += chain.m_centerOffset.z;

		if (std::fabs(half.x - chain.m_runtimeHalfExtents.x) > 1.0e-4f ||
			std::fabs(half.y - chain.m_runtimeHalfExtents.y) > 1.0e-4f ||
			std::fabs(half.z - chain.m_runtimeHalfExtents.z) > 1.0e-4f ||
			std::fabs(center.x - chain.m_runtimeCenter.x) > 1.0e-4f ||
			std::fabs(center.y - chain.m_runtimeCenter.y) > 1.0e-4f ||
			std::fabs(center.z - chain.m_runtimeCenter.z) > 1.0e-4f)
		{
			chain.m_meshDirty = true;
		}

		chain.m_runtimeHalfExtents = half;
		chain.m_runtimeCenter = center;
	}
}

namespace
{
	// 読み込み中（遷移の幕の裏）に鎖の画像を読んでおく。最初の描画で読むと、ステージが見えた瞬間に止まる。
	void PreloadChainTextures(ECS::World& world)
	{
		world.View<cmp_ChainLock>(
			[&](ECS::Entity, cmp_ChainLock& chain)
			{
				if (chain.m_textureDirty && !chain.m_texturePath.empty() && !chain.m_editorLastTextureLoadFailed)
				{
					chain.LoadTextureFromPath(chain.m_texturePath);
				}
			});
	}

	// 指数的に寄せる。フレームレートが変わっても寄り方が変わらない形にする。
	void MoveTowardWorld(ECS::World& world, ECS::Entity entity, ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& current, const DirectX::XMFLOAT3& target, float smoothing, float step)
	{
		const float blend = 1.0f - std::exp(-smoothing * step);
		const DirectX::XMFLOAT3 nextWorld(
			current.x + (target.x - current.x) * blend,
			current.y + (target.y - current.y) * blend,
			current.z + (target.z - current.z) * blend);
		ApplyLocalPosition(world, entity, transform, WorldToLocalPosition(world, entity, transform, nextWorld));
	}

	void InitializeKeyRuntime(cmp_KeyItem& key, const ECS::TransformComponent& transform)
	{
		key.m_runtimeStartPosition = {
			transform.transform.position.x,
			transform.transform.position.y,
			transform.transform.position.z
		};
		// 吸い込まれる演出で縮めるので、元の大きさを覚えておく。
		key.m_runtimeBaseScale = {
			transform.transform.scale.x,
			transform.transform.scale.y,
			transform.transform.scale.z
		};
		key.m_runtimeModelHidden = false;
		key.m_runtimeInitialized = true;
		key.m_runtimeStatus = "置かれている";
	}

	// 前のフレームで立った合図をここで1回だけ流す。Respawn も位置と見た目をここで戻す。
	void FlushKeyEvents(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key, ECS::TransformComponent& transform)
	{
		if (key.m_runtimePickedUpThisFrame)
		{
			key.m_runtimePickedUpThisFrame = false;
			NODEGRAPH_SIGNAL(world, entity, KeyItemPickedUp);
		}
		if (key.m_runtimeDroppedThisFrame)
		{
			key.m_runtimeDroppedThisFrame = false;
			NODEGRAPH_SIGNAL(world, entity, KeyItemDropped);
		}
		if (key.m_runtimeUsedThisFrame)
		{
			key.m_runtimeUsedThisFrame = false;
			// 受信ノードがつながっていれば、音・エフェクトはノード側で鳴らす。
			PlayCuesUnlessNodeHandles(world, entity, KeyItemUsed.key, key.m_useEffectCue, key.m_useSoundCue);
			NODEGRAPH_SIGNAL(world, entity, KeyItemUsed);
		}
		if (key.m_runtimeRespawnRequested)
		{
			key.m_runtimeRespawnRequested = false;
			RestoreKeyToStart(world, entity, key, transform);
			key.m_runtimeStatus = "置かれている";
		}
	}

	void PickUpKey(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key, ECS::Entity holder)
	{
		key.PickUp(holder);
		// 自動計測（自動操縦）で、どの鍵をいつ拾ったかを追えるようにする。
		if (Debug::CpuScopeProfiler::IsEnabled()) Debug::CpuScopeProfiler::Record("Event/Key picked", 1.0, key.m_keyId.c_str());
		key.m_runtimePickupOrder = ++g_keyPickupCounter;
		// 列の最後尾に付く。番号は次のフレームで振り直すが、1フレームだけ先頭へ飛ばないように先に数えておく。
		world.View<cmp_KeyItem>(
			[&](ECS::Entity, cmp_KeyItem& other)
			{
				if (&other != &key && other.IsHeld() && other.m_runtimeHolder == holder) ++key.m_runtimeQueueIndex;
			});
		InheritTrailFromHeldKey(world, key, holder);
		// 「鍵を拾った」受信ノードがつながっていれば、音・エフェクトはノード側で鳴らす (合図は次のフレームに出る)。
		PlayCuesUnlessNodeHandles(world, entity, KeyItemPickedUp.key, key.m_pickupEffectCue, key.m_pickupSoundCue);
	}

	// 置いてある間はゆっくり回して見つけてもらい、プレイヤーが範囲に入ったら拾われる。
	void UpdateIdleKey(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key, ECS::TransformComponent& transform,
		const std::vector<PlayerRef>& players, float step)
	{
		key.m_runtimeSpinRadians += DirectX::XMConvertToRadians(key.m_spinDegreesPerSecond) * step;
		transform.transform.rotation.y = key.m_runtimeSpinRadians;
		transform.transform.MarkDirty();
		transform.world = ECS::EntityTransformUtility::BuildFreshWorld(world, entity);
		transform.dirty = true;

		const DirectX::XMFLOAT3 keyWorld = WorldPositionOf(transform);
		const float sampleY = keyWorld.y + key.m_pickupHeightOffset;
		const float radiusSq = key.m_pickupRadius * key.m_pickupRadius;
		for (const PlayerRef& p : players)
		{
			// 横（XZ）と縦（Y）を分けて見る。プレイヤーの原点が足元にあると、
			// 球判定では浮かせた鍵との縦の差だけで半径を使い切ってしまう。
			const float dx = keyWorld.x - p.position.x;
			const float dz = keyWorld.z - p.position.z;
			if (dx * dx + dz * dz > radiusSq) continue;
			if (std::fabs(sampleY - p.position.y) > key.m_pickupHeightRange) continue;

			PickUpKey(world, entity, key, p.entity);
			return;
		}
	}

	// 鍵の大きさ。拾った瞬間のふくらみと、カメラに近すぎる時の縮小を掛け合わせる。
	void UpdateHeldKeyScale(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key, ECS::TransformComponent& transform,
		const DirectX::XMFLOAT3& current, float step)
	{
		// 拾った瞬間だけ一度ふくらんで戻る。画像が無くても「取れた」が分かる。
		float pop = 1.0f;
		const bool popping = key.m_runtimePopTimer > 0.0f;
		if (popping)
		{
			key.m_runtimePopTimer = (std::max)(0.0f, key.m_runtimePopTimer - step);
			const float total = (std::max)(key.m_pickupPopSeconds, 1.0e-4f);
			const float t01 = std::clamp(1.0f - key.m_runtimePopTimer / total, 0.0f, 1.0f);
			pop = 1.0f + std::sin(t01 * DirectX::XM_PI) * 0.45f;
			key.m_runtimeSpinRadians += DirectX::XMConvertToRadians(540.0f) * step;
			transform.transform.rotation.y = key.m_runtimeSpinRadians;
		}

		// カメラのすぐ前に来たら小さくする。プレイヤーの後ろを付いてくるので、
		// 狭い通路でカメラが寄ると、鍵が画面いっぱいに映って前が見えなくなっていた。
		float shrinkTarget = 1.0f;
		if (const Camera* camera = Camera::GetActiveCamera())
		{
			const auto& cm = camera->GetCameraMatrix();
			const float camDist = std::sqrt(DistanceSq(current, DirectX::XMFLOAT3(cm._41, cm._42, cm._43)));
			constexpr float kShrinkNear = 1.2f;
			constexpr float kShrinkFar = 3.6f;
			const float u = std::clamp((camDist - kShrinkNear) / (kShrinkFar - kShrinkNear), 0.0f, 1.0f);
			shrinkTarget = 0.2f + 0.8f * (u * u * (3.0f - 2.0f * u));
		}
		const float shrinkPrev = key.m_runtimeCameraShrink;
		key.m_runtimeCameraShrink += (shrinkTarget - key.m_runtimeCameraShrink) * (1.0f - std::exp(-10.0f * step));
		if (popping || std::fabs(key.m_runtimeCameraShrink - shrinkPrev) > 1.0e-4f)
		{
			const float k = pop * key.m_runtimeCameraShrink;
			ApplyLocalScale(world, entity, transform, DirectX::XMFLOAT3(
				key.m_runtimeBaseScale.x * k,
				key.m_runtimeBaseScale.y * k,
				key.m_runtimeBaseScale.z * k));
		}
	}

	// 持ち主の通った跡をたどって後ろを付いていく。持ち主が消えたら落とす。
	void UpdateHeldKey(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key, ECS::TransformComponent& transform, float step)
	{
		const auto* holderTransform = (key.m_runtimeHolder.IsValid() && world.IsAlive(key.m_runtimeHolder))
			? world.Get<ECS::TransformComponent>(key.m_runtimeHolder)
			: nullptr;
		if (!holderTransform)
		{
			key.Drop();
			return;
		}

		const DirectX::XMFLOAT3 holderWorld = WorldPositionOf(*holderTransform);
		key.PushTrailPoint(holderWorld, kTrailMinStep);

		DirectX::XMFLOAT3 target = holderWorld;
		// 複数持っている時は拾った順に列になる。先頭は「後ろの距離」、以降は間隔ずつ下がる。
		key.ResolveTrailPoint(
			key.m_followDistance + static_cast<float>(key.m_runtimeQueueIndex) * key.m_followSpacing, target);
		target.y += key.m_followHeight;
		// ふわふわ。追従の目標そのものを揺らすので、寄り方の速さと自然に混ざる。
		if (key.m_bobAmplitude > 0.0f && key.m_bobHz > 0.0f)
		{
			target.y += std::sin(key.m_runtimeTimeSeconds * key.m_bobHz * DirectX::XM_2PI) * key.m_bobAmplitude;
		}

		// 位置は大きさを変える前に読む (大きさを変えると world を作り直すため)。
		const DirectX::XMFLOAT3 current = WorldPositionOf(transform);
		UpdateHeldKeyScale(world, entity, key, transform, current, step);
		MoveTowardWorld(world, entity, transform, current, target, key.m_followSmoothing, step);
	}

	// 鎖へ吸い込まれながら、回って縮んで消える。
	// ここで消さないと、使い終わった鍵が空中に浮いたまま残る。
	void UpdateUsedKey(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key, ECS::TransformComponent& transform, float step)
	{
		if (key.m_runtimeModelHidden) return;

		key.m_runtimeUseTimer += step;
		const float total = (std::max)(key.m_useSeconds, 1.0e-4f);
		const float t = std::clamp(key.m_runtimeUseTimer / total, 0.0f, 1.0f);

		key.m_runtimeSpinRadians += DirectX::XMConvertToRadians(kAbsorbSpinDegreesPerSecond) * step;
		transform.transform.rotation.y = key.m_runtimeSpinRadians;
		ApplyLocalScale(world, entity, transform, DirectX::XMFLOAT3(
			key.m_runtimeBaseScale.x * (1.0f - t),
			key.m_runtimeBaseScale.y * (1.0f - t),
			key.m_runtimeBaseScale.z * (1.0f - t)));

		if (key.m_runtimeHasUseTarget)
		{
			MoveTowardWorld(world, entity, transform, WorldPositionOf(transform), key.m_runtimeUseTargetWorld, kAbsorbSmoothing, step);
		}

		if (t >= 1.0f)
		{
			SetKeyModelVisible(world, entity, false);
			key.m_runtimeModelHidden = true;
			key.m_runtimeStatus = "使用済み / 消えた";
		}
	}

	void UpdateKey(ECS::World& world, ECS::Entity entity, cmp_KeyItem& key, ECS::TransformComponent& transform,
		const std::vector<PlayerRef>& players, float step, bool rewinding)
	{
		key.SanitizeValues();
		if (!key.m_runtimeInitialized) InitializeKeyRuntime(key, transform);
		ApplyKeyColor(world, entity, key);

		if (!key.m_enabled) return;
		// 巻き戻し中は持っている鍵の追従だけ進める。
		if (rewinding && !key.IsHeld()) return;
		if (!rewinding) key.m_runtimeTimeSeconds += step;

		FlushKeyEvents(world, entity, key, transform);

		switch (key.GetState())
		{
		case cmp_KeyItem::State::Idle: UpdateIdleKey(world, entity, key, transform, players, step); break;
		case cmp_KeyItem::State::Held: UpdateHeldKey(world, entity, key, transform, step); break;
		case cmp_KeyItem::State::Used: UpdateUsedKey(world, entity, key, transform, step); break;
		default: break;
		}
	}

	void FlushChainEvents(ECS::World& world, ECS::Entity entity, cmp_ChainLock& chain)
	{
		if (chain.m_runtimeUnlockedThisFrame)
		{
			chain.m_runtimeUnlockedThisFrame = false;
			PlayCuesUnlessNodeHandles(world, entity, ChainLockUnlocked.key, chain.m_unlockEffectCue, chain.m_unlockSoundCue);
			NODEGRAPH_SIGNAL(world, entity, ChainLockUnlocked);
		}
		if (chain.m_runtimeLockedThisFrame)
		{
			chain.m_runtimeLockedThisFrame = false;
			// 掛け直したら通せんぼもオーラも戻す。
			if (chain.m_disableTargetColliderOnUnlock) SetTargetColliderEnabled(world, entity, true);
			if (chain.m_disableTargetAuraOnUnlock) SetTargetAuraEnabled(world, entity, true);
			NODEGRAPH_SIGNAL(world, entity, ChainLockLocked);
		}
		if (chain.m_runtimePlayerNearEnteredThisFrame)
		{
			chain.m_runtimePlayerNearEnteredThisFrame = false;
			NODEGRAPH_SIGNAL(world, entity, ChainLockPlayerNear);
		}
	}

	// 解除演出。消え終わったら通せんぼとオーラを外し、扉を動かす。
	void UpdateUnlockingChain(ECS::World& world, ECS::Entity entity, cmp_ChainLock& chain, float step)
	{
		chain.m_runtimeUnlockTimer += step;
		const float total = (std::max)(chain.m_unlockSeconds, 1.0e-4f);
		chain.m_runtimeVisibility = std::clamp(1.0f - chain.m_runtimeUnlockTimer / total, 0.0f, 1.0f);
		if (chain.m_runtimeUnlockTimer < chain.m_unlockSeconds) return;

		chain.UnlockImmediate();
		if (chain.m_disableTargetColliderOnUnlock) SetTargetColliderEnabled(world, entity, false);
		if (chain.m_disableTargetAuraOnUnlock) SetTargetAuraEnabled(world, entity, false);
		// 鎖が消え終わってから扉を動かす。
		// ノードで組んでも同じだが、これが無いと配線を1本忘れただけで
		// 「鎖は外れたのに扉が開かない」行き止まりになる。
		if (chain.m_moveTargetOnUnlock)
		{
			if (auto* mover = world.Get<cmp_OffsetMover>(entity)) mover->MoveToEnd();
		}
		// 扉が動く音は cmp_OffsetMover が動き出した時に鳴らすので、ここでは既定の音を足さない。
		PlayCuesUnlessNodeHandles(world, entity, ChainLockOpened.key, chain.m_openEffectCue, chain.m_openSoundCue);
		NODEGRAPH_SIGNAL(world, entity, ChainLockOpened);
	}

	// 施錠中の鎖。鎖へ近づくだけでは外れない。
	// 外すのは解放ゾーン（置いたもの・自動の解除スポット）の判定（ChainUnlockZoneLogic）、
	// ノードの Unlock Chain、連動グループだけ。円で示した「鍵を使う場所」以外では外れないようにする。
	void UpdateLockedChain(cmp_ChainLock& chain)
	{
		chain.m_runtimeKeyReady = false;
		if (chain.IsZoneControlled())
		{
			// 自動の解除スポットは鎖自身の円なので、円に入ったことを「近づいた」として伝える
			// （PlayerNear の合図をノードで使っていても、そのまま動くように）。
			const bool wasNearInZone = chain.m_runtimePlayerNear;
			chain.m_runtimePlayerNear = chain.m_runtimeAutoSpotHost && chain.m_runtimeAutoSpot.m_runtimePlayerInside;
			if (chain.m_runtimePlayerNear && !wasNearInZone) chain.m_runtimePlayerNearEnteredThisFrame = true;
			chain.m_runtimeStatus = chain.UsesAutoSpot()
				? "施錠中 / 解除スポット（緑の円）に入るのを待っている"
				: "施錠中 / 解放ゾーンの円に入るのを待っている";
			return;
		}

		chain.m_runtimePlayerNear = false;
		chain.m_runtimeStatus = "施錠中 / 解放ゾーンが無い（このままでは外れない）";
	}

	void UpdateChain(ECS::World& world, ECS::Entity entity, cmp_ChainLock& chain, float step)
	{
		chain.SanitizeValues();
		ResolveChainBox(world, entity, chain);
		FlushChainEvents(world, entity, chain);
		if (!chain.m_enabled) return;

		if (Debug::CpuScopeProfiler::IsEnabled())
		{
			const std::string entityTag = "entity " + std::to_string(entity.index);
			Debug::CpuScopeProfiler::Record("ChainLock/state", static_cast<double>(chain.m_runtimeState), entityTag.c_str());
		}

		chain.m_runtimeTimeSeconds += step;
		if (chain.m_runtimeShakeTimer > 0.0f)
		{
			chain.m_runtimeShakeTimer = (std::max)(0.0f, chain.m_runtimeShakeTimer - step);
		}

		if (chain.GetState() == cmp_ChainLock::State::Unlocking)
			UpdateUnlockingChain(world, entity, chain, step);
		else if (chain.GetState() == cmp_ChainLock::State::Locked)
			UpdateLockedChain(chain);
	}

	// 連動グループの外し漏れを拾う。
	// 鍵は最初の1枚で消費されるので、残りはここで外さないと開かないままになる。
	void UnlockGroupedChains(ECS::World& world, const std::vector<std::string>& unlockedGroups)
	{
		if (unlockedGroups.empty()) return;
		world.View<cmp_ChainLock>(
			[&](ECS::Entity, cmp_ChainLock& chain)
			{
				if (!chain.m_enabled || chain.m_groupId.empty()) return;
				if (chain.GetState() != cmp_ChainLock::State::Locked) return;
				if (std::find(unlockedGroups.begin(), unlockedGroups.end(), chain.m_groupId) == unlockedGroups.end()) return;
				chain.m_runtimeKeyReady = true;
				chain.Unlock();
				chain.m_runtimeStatus = "連動して解除";
			});
	}
}

void ECS::sys_KeyChain::Update(World& world, float dt)
{
	if (world.IsInitializationPass())
	{
		PreloadChainTextures(world);
	}

	if (!ShouldRunGameSimulationSafe()) return;
	// 巻き戻し中は ECS の dt が 0 になる。プレイヤーは巻き戻しで動くので、
	// 持っている鍵の追従だけ実時間で進め、それ以外（拾う・鎖・演出）は止めておく。
	const bool rewinding = GamePauseState::GetTimeFlowMode() == GamePauseState::TimeFlowMode::Rewind;
	const float step = rewinding ? ClampDelta(DELTA_TIME) : ClampDelta(dt);

	const std::vector<PlayerRef> players = CollectPlayers(world);
	AssignKeyQueue(world);

	// 鍵を先に進めてから鎖を判定する。拾ったフレームのうちに鎖が外れる。
	world.View<cmp_KeyItem, TransformComponent>(
		[&](Entity entity, cmp_KeyItem& key, TransformComponent& transform)
		{
			UpdateKey(world, entity, key, transform, players, step, rewinding);
		});

	// どの鎖が解放ゾーンに任されているかを先に決める。鎖の判定がこれを見る。
	ChainUnlockZoneLogic::CountZonesPerChain(world);

	// 巻き戻し中は鎖を外したり揺らしたりしない。地面の円だけは出し続ける。
	if (!rewinding)
	{
		// 外れた鎖の連動グループ。同じ門を2枚に分けてあっても鍵1本で開くようにする。
		std::vector<std::string> unlockedGroups;
		// ゾーン → 鎖の順。ゾーンで外した鎖は、同じフレームのうちに解除演出が始まる。
		ChainUnlockZoneLogic::UpdateZones(world, players, unlockedGroups, step);
		world.View<cmp_ChainLock>(
			[&](Entity entity, cmp_ChainLock& chain)
			{
				UpdateChain(world, entity, chain, step);
			});
		UnlockGroupedChains(world, unlockedGroups);
	}

	ChainUnlockZoneLogic::PushGroundIndicators(world);
}

void ECS::sys_KeyChain::Draw(World& world)
{
	const auto pass = world.GetCurrentDrawPass();
	auto& shader = ShaderManager::Instance().Standard();
	// 鎖は板ポリの重ね描き。影と速度のパスへは出さない。
	if (shader.IsShadowPass() || shader.IsVelocityPass()) return;

	// 「鍵の色に合わせる」の色を決める。Edit中も同じ色で見えるよう、Update ではなくここで行う。
	ResolveChainKeyColors(world);

	world.View<cmp_ChainLock, TransformComponent>(
		[&](Entity entity, cmp_ChainLock& chain, TransformComponent& transform)
		{
			if (!chain.m_enabled) return;
			if ((chain.m_drawPhase & pass) == DrawPhase3D::None) return;
			if (chain.m_runtimeVisibility <= 1.0e-3f) return;

			ResolveChainBox(world, entity, chain);
			if (!chain.EnsureMeshBuilt() || !chain.m_polygon) return;

			if (chain.m_textureDirty && !chain.m_texturePath.empty() && !chain.m_editorLastTextureLoadFailed)
			{
				chain.LoadTextureFromPath(chain.m_texturePath);
			}

			// 箱の中心を軸にして拡大する。中心がずれたモデルでも、
			// 片側だけ伸びずにその場で膨らむ。
			const DirectX::XMFLOAT3 boxCenter = chain.m_runtimeCenter;
			const Math::Matrix toOrigin = Math::Matrix::CreateTranslation(-boxCenter.x, -boxCenter.y, -boxCenter.z);
			const Math::Matrix fromOrigin = Math::Matrix::CreateTranslation(boxCenter.x, boxCenter.y, boxCenter.z);

			// 鍵が足りない時の揺れ。残り時間で減衰させ、すっと収める。
			Math::Matrix shakeMatrix = Math::Matrix::Identity;
			if (chain.m_runtimeShakeTimer > 0.0f)
			{
				const float decay = std::clamp(chain.m_runtimeShakeTimer / kShakeSeconds, 0.0f, 1.0f);
				const float phase = (kShakeSeconds - chain.m_runtimeShakeTimer) * kShakeHz * DirectX::XM_2PI;
				const float swing = std::sin(phase) * kShakeMeters * decay;
				shakeMatrix = Math::Matrix::CreateTranslation(swing, 0.0f, swing * 0.5f);
			}

			const auto shellWorld = [&](float uniformScale)
			{
				return toOrigin *
					Math::Matrix::CreateScale(uniformScale, uniformScale, uniformScale) *
					fromOrigin * transform.world * shakeMatrix;
			};

			// カメラがその箱の内側（少し外まで含む）にある時は描かない。
			// 半透明の面が画面全体を覆い、解除の瞬間に画面が金色に塗りつぶされるのを防ぐ。
			DirectX::XMFLOAT3 cameraWorld{};
			const Camera* activeCamera = Camera::GetActiveCamera();
			if (activeCamera)
			{
				const auto& cm = activeCamera->GetCameraMatrix();
				cameraWorld = DirectX::XMFLOAT3(cm._41, cm._42, cm._43);
			}
			const auto cameraInside = [&](const Math::Matrix& boxWorld)
			{
				if (!activeCamera) return false;
				DirectX::XMVECTOR det{};
				const DirectX::XMMATRIX inv = DirectX::XMMatrixInverse(&det, static_cast<DirectX::XMMATRIX>(boxWorld));
				DirectX::XMFLOAT3 local{};
				DirectX::XMStoreFloat3(&local, DirectX::XMVector3Transform(
					DirectX::XMVectorSet(cameraWorld.x, cameraWorld.y, cameraWorld.z, 1.0f), inv));
				const DirectX::XMFLOAT3& c = chain.m_runtimeCenter;
				const DirectX::XMFLOAT3& h = chain.m_runtimeHalfExtents;
				constexpr float kNearMargin = 0.35f; // ニアクリップで面が切れて見える距離
				return std::fabs(local.x - c.x) < h.x + kNearMargin &&
					std::fabs(local.y - c.y) < h.y + kNearMargin &&
					std::fabs(local.z - c.z) < h.z + kNearMargin;
			};

			// 解除中は少し膨らませながら薄くする。箱がその場で弾けるように見せる。
			const float burst01 = 1.0f - chain.m_runtimeVisibility;
			const Math::Matrix drawWorld = shellWorld(1.0f + burst01 * 0.12f);

			DirectX::XMFLOAT4 color = chain.ResolvedColor();
			color.w *= chain.m_runtimeVisibility;

			// 施錠中はゆっくり明滅させる。止まった飾りに見えず、
			// 「今ロックされている」ことがひと目で伝わる。
			if (chain.m_lockedPulse && chain.GetState() == cmp_ChainLock::State::Locked &&
				chain.m_lockedPulseHz > 0.0f && chain.m_lockedPulseDepth > 0.0f)
			{
				const float wave = 0.5f + 0.5f * std::sin(
					chain.m_runtimeTimeSeconds * chain.m_lockedPulseHz * DirectX::XM_2PI);
				const float gain = 1.0f - chain.m_lockedPulseDepth * (1.0f - wave);
				color.x *= gain;
				color.y *= gain;
				color.z *= gain;
			}

			// 半透明で描く。不透明パスだとアルファ0.5で切り抜かれて消える演出のフェードが効かず、
			// 深度プリパスにも入るため、弾ける殻が見えないまま壁に紺色の鎖の影だけが落ちていた。
			shader.PushDrawStateOverride(true, true);
			if (!cameraInside(drawWorld))
			{
				shader.DrawPolygonTranslucent(*chain.m_polygon,
					static_cast<DirectX::XMMATRIX>(drawWorld),
					color);
			}

			// 弾ける演出。同じ箱を外側へ広げて薄く重ねるだけなので、
			// 鎖の形のまま砕けて散ったように見える。専用のメッシュも画像も要らない。
			if (chain.m_burstOnUnlock && chain.GetState() == cmp_ChainLock::State::Unlocking)
			{
				for (int shell = 1; shell <= 2; ++shell)
				{
					const float grow = 1.0f + burst01 * (0.35f * static_cast<float>(shell) + 0.15f);
					const Math::Matrix shellMatrix = shellWorld(grow);

					DirectX::XMFLOAT4 shellColor = chain.ResolvedColor();
					shellColor.w *= chain.m_runtimeVisibility * (0.45f / static_cast<float>(shell));
					if (shellColor.w <= 1.0e-3f) continue;
					if (cameraInside(shellMatrix)) continue;

					shader.DrawPolygonTranslucent(*chain.m_polygon,
						static_cast<DirectX::XMMATRIX>(shellMatrix),
						shellColor);
				}
			}
			shader.PopDrawStateOverride(true, true);
		});
}

DrawPhase3D ECS::sys_KeyChain::CollectActiveDrawPhases(World& world)
{
	DrawPhase3D phases = DrawPhase3D::None;
	world.View<cmp_ChainLock>(
		[&](Entity, cmp_ChainLock& chain)
		{
			if (chain.m_enabled && chain.m_runtimeVisibility > 1.0e-3f) phases |= chain.m_drawPhase;
		});
	return phases;
}

void ECS::sys_KeyChain::EditorPreview(World& world, float dt)
{
	if (ShouldRunGameSimulationSafe()) return;

	// Play を止めたら、鍵を置いてあった場所へ戻し、鎖を掛け直す。
	world.View<cmp_KeyItem, TransformComponent>(
		[&](Entity entity, cmp_KeyItem& key, TransformComponent& transform)
		{
			// Edit中も鍵の色を見せる。色を変えたらすぐ Game 画面へ出る。
			ApplyKeyColor(world, entity, key);
			if (!key.m_runtimeInitialized) return;
			RestoreKeyToStart(world, entity, key, transform);
			key.ResetRuntime();
			key.m_runtimeStatus = "Edit中 / 開始位置へ復元";
		});

	world.View<cmp_ChainLock>(
		[&](Entity entity, cmp_ChainLock& chain)
		{
			if (chain.IsLocked() && chain.m_runtimeVisibility >= 1.0f) return;
			chain.ResetRuntime();
			// 切った当たり判定もオーラも戻す。Playを止めた時点で壁は元通りになる。
			if (chain.m_disableTargetColliderOnUnlock) SetTargetColliderEnabled(world, entity, true);
			if (chain.m_disableTargetAuraOnUnlock) SetTargetAuraEnabled(world, entity, true);
			ResolveChainBox(world, entity, chain);
		});

	// 解放ゾーンも Play 前の状態へ戻し、Edit 中も円を出して置き場所を確かめられるようにする。
	// 先に数え直す。どの鎖が自動の解除スポットを出すかが、ResetForEdit の置き直しに要る。
	ChainUnlockZoneLogic::CountZonesPerChain(world);
	ChainUnlockZoneLogic::ResetForEdit(world, ClampDelta(dt));
	ChainUnlockZoneLogic::PushGroundIndicators(world);
}

namespace HRGen_sys_KeyChain
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_KeyChain);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_KeyChain>();
	}

	static BaseScene* CurrentSceneForWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene || &scene->GetECS() != &world) return nullptr;
		return scene;
	}

	static void ConfigureTargetNode(Debug::NodeGraph::NodeGraphNode& node, const char* title)
	{
		node.title = title;
		node.SetParam("targetName", std::string());
		node.cooldownSeconds = 0.0f;
	}

	static void DrawTargetInspector(Debug::NodeGraph::FunctionContext& context, const char* label)
	{
		if (!context.node) return;
		std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
		ImGui::TextWrapped("対象Entityを指定します。空欄ならこのノードのEntityです。");

		ImGui::PushID(label);
		const std::string preview = targetName.empty() ? std::string("self / this") : targetName;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			const bool selfSelected = targetName.empty() || targetName == "self" || targetName == "this";
			if (ImGui::Selectable("自分自身###self / this", selfSelected)) targetName.clear();
			if (context.world)
			{
				if (BaseScene* scene = CurrentSceneForWorld(*context.world))
				{
					for (auto& obj : scene->GetECSGameObjects())
					{
						if (!obj.IsValid()) continue;
						const std::string& objectName = obj.GetName();
						if (objectName.empty()) continue;
						const bool selected = targetName == objectName;
						if (ImGui::Selectable(objectName.c_str(), selected)) targetName = objectName;
					}
				}
			}
			ImGui::EndCombo();
		}
		ImGui::PopID();

		context.node->SetParam("targetName", targetName);
	}

	static void DrawKeyInspector(Debug::NodeGraph::FunctionContext& context) { DrawTargetInspector(context, "Key Item Entity"); }
	static void DrawChainInspector(Debug::NodeGraph::FunctionContext& context) { DrawTargetInspector(context, "Chain Lock Entity"); }

	template <class T>
	static T* ResolveComponent(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.world || !context.node) return nullptr;
		const std::string targetName = context.node->GetParam<std::string>("targetName", std::string());
		const ECS::Entity entity = KeyChainShared::ResolveNamedEntity(*context.world, context.entity, targetName);
		if (!entity.IsValid() || !context.world->IsAlive(entity)) return nullptr;
		return context.world->Get<T>(entity);
	}

	static void ConfigureKeyDrop(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Drop Key"); }
	static void ConfigureKeyRespawn(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Respawn Key"); }
	static void ConfigureKeyRequireHeld(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "If Key Held"); n.conditionInvert = false; }
	static void ConfigureChainUnlock(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Unlock Chain"); }
	static void ConfigureChainLock(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "Lock Chain"); }
	static void ConfigureChainRequireUnlocked(Debug::NodeGraph::NodeGraphNode& n) { ConfigureTargetNode(n, "If Chain Unlocked"); n.conditionInvert = false; }

	static void ExecuteKeyDrop(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* key = ResolveComponent<cmp_KeyItem>(context)) key->Drop();
	}

	static void ExecuteKeyRespawn(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* key = ResolveComponent<cmp_KeyItem>(context)) key->RequestRespawn();
	}

	static void ExecuteKeyRequireHeld(Debug::NodeGraph::FunctionContext& context)
	{
		const auto* key = ResolveComponent<cmp_KeyItem>(context);
		bool pass = key && key->IsHeld();
		if (context.node && context.node->conditionInvert) pass = !pass;
		if (!pass)
		{
			context.continueExecution = false;
			context.nextOverrideId = -1;
		}
	}

	static void ExecuteChainUnlock(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* chain = ResolveComponent<cmp_ChainLock>(context)) chain->Unlock();
	}

	static void ExecuteChainLock(Debug::NodeGraph::FunctionContext& context)
	{
		if (auto* chain = ResolveComponent<cmp_ChainLock>(context)) chain->Lock();
	}

	static void ExecuteChainRequireUnlocked(Debug::NodeGraph::FunctionContext& context)
	{
		const auto* chain = ResolveComponent<cmp_ChainLock>(context);
		bool pass = chain && chain->IsUnlocked();
		if (context.node && context.node->conditionInvert) pass = !pass;
		if (!pass)
		{
			context.continueExecution = false;
			context.nextOverrideId = -1;
		}
	}

	static void RegisterNodeFunctions(uint64_t ownerId)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();
		registry.RegisterRaw("KeyItem.Drop", "Drop Key", "Key Item",
			"持っている鍵をその場へ置きます。",
			440, ownerId, &ConfigureKeyDrop, &DrawKeyInspector, &ExecuteKeyDrop, nullptr, std::string_view{});
		registry.RegisterRaw("KeyItem.Respawn", "Respawn Key", "Key Item",
			"鍵を最初に置かれていた場所へ戻します。使用済みの鍵も復活します。",
			441, ownerId, &ConfigureKeyRespawn, &DrawKeyInspector, &ExecuteKeyRespawn, nullptr, std::string_view{});
		registry.RegisterRaw("KeyItem.RequireHeld", "If Key Held", "Key Item",
			"その鍵をプレイヤーが持っている時だけOUTへ通します。",
			442, ownerId, &ConfigureKeyRequireHeld, &DrawKeyInspector, &ExecuteKeyRequireHeld, nullptr, std::string_view{});

		registry.RegisterRaw("ChainLock.Unlock", "Unlock Chain", "Chain Lock",
			"鎖を外します。鍵を使わず、日向スイッチなど別の条件で外したい時に使います。",
			445, ownerId, &ConfigureChainUnlock, &DrawChainInspector, &ExecuteChainUnlock, nullptr, std::string_view{});
		registry.RegisterRaw("ChainLock.Lock", "Lock Chain", "Chain Lock",
			"鎖を掛け直します。",
			446, ownerId, &ConfigureChainLock, &DrawChainInspector, &ExecuteChainLock, nullptr, std::string_view{});
		registry.RegisterRaw("ChainLock.RequireUnlocked", "If Chain Unlocked", "Chain Lock",
			"鎖が外れている時だけOUTへ通します。",
			447, ownerId, &ConfigureChainRequireUnlocked, &DrawChainInspector, &ExecuteChainRequireUnlocked, nullptr, std::string_view{});
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
	}
}

void Register_sys_KeyChain(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_KeyChain, 903, &HRGen_sys_KeyChain::InstallFeature);

	HRGen_sys_KeyChain::RegisterNodeFunctions(ownerId);
	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_KeyChain, &HRGen_sys_KeyChain::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_KeyChain::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_KeyChain::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
