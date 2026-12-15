#pragma once

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <DirectXMath.h>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

namespace ECS
{
	// 動く壁・床（cmp_MovingWall / cmp_OffsetMover）に「なぜ動いているのか」が見て分かる部品を付ける。
	//
	//   歯車: 横に動く物は、側面の下に車輪のような歯車（と、噛み合う小さな歯車）を付けて転がす。
	//         縦に動く扉・壁・床は、前後の面の後ろ側の端に歯車を付けて一緒に上下させ、移動量に合わせて回す。
	//   風  : 通り道の端（縦に動く床なら一番下）に送風機を置き、羽根を回して風の筋を床へ流す。
	//
	// 部品の回り方・風の量は、毎フレーム本体の「実際の位置」から決める（開始位置からの移動量と、前フレームとの差）。
	// そのため、速さ・向き・止まっている間・早送り・巻き戻し・鎖での停止に、別の状態を持たずにそのまま連動する。
	//
	// 部品は Play 中だけ作る見た目専用の Entity（Transform + cmp_ModelRenderer。保存しない・当たり判定なし・影なし）。
	// Play を止めたら消す。影を落とさないのは、日向スイッチが影で日当たりを判定しているため。
	// installer order は sys_OffsetMover(902) の後、sys_Player(1000) の前。本体の位置が決まった後に置く。
	class sys_MoverMotiveFx final : public ISystem
	{
	public:
		// 巻き戻し中（本体の Transform が書き戻される）も、部品を逆向きに回すため動かす。
		bool RunsDuringTimeRewind() const override { return true; }
		bool RunsDuringTimePause() const override { return true; }

		SystemPhaseMask GetPhaseMask() const override
		{
			// PreUpdate: Play中の部品の作成・更新。
			// EditorPreview: Play終了後に部品を消す。
			return PhaseBit(SystemPhase::PreUpdate) | PhaseBit(SystemPhase::EditorPreview);
		}

		void PreUpdate(World& world, float dt) override;
		void EditorPreview(World& world, float dt) override;

		enum class PartKind : int { Gear = 0, Fan = 1, Streak = 2 };

		struct Part
		{
			Entity entity{};
			PartKind kind = PartKind::Gear;
			// true なら center は本体の位置からの相対（一緒に動く）。false ならワールドに固定。
			bool attached = false;
			DirectX::XMFLOAT3 center{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 axis{ 0.0f, 1.0f, 0.0f };
			float radius = 1.0f;
			// 回転角 = 移動量(m) × spinPerMeter + phase。
			float spinPerMeter = 0.0f;
			float phase = 0.0f;
			// 風の筋だけが使う。通り道の上の位置(0〜1)と、送風機の円の中での位置。
			float u = 0.0f;
			float lateralAngle = 0.0f;
			float lateral01 = 0.0f;
		};

		struct Runtime
		{
			Entity owner{};
			int requestedStyle = 0;
			float requestedScale = 1.0f;
			bool built = false;
			// 本体の System が開始位置を記録する前（ステージ開始演出中）に、今の位置を開始位置として作ったか。
			bool provisionalStart = false;
			int style = 0;  // 実際に出している形（MoverMotiveVisual::Style。Auto は解決済み）
			DirectX::XMFLOAT3 startTranslation{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 direction{ 0.0f, 0.0f, 1.0f };
			DirectX::XMFLOAT3 startBoxCenter{ 0.0f, 0.0f, 0.0f };
			// 風
			DirectX::XMFLOAT3 fanCenter{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 flowAxis{ 0.0f, 1.0f, 0.0f };  // 送風機 → 本体
			float fanRadius = 1.0f;
			float moverExtentAlongFlow = 0.0f;
			float intensity = 0.0f;
			float flowSign = 1.0f;
			// 前フレームの移動量（速さを出す）。
			float lastTravel = 0.0f;
			bool hasLastTravel = false;
			uint32_t random = 0x9E3779B9u;
			std::vector<Part> parts;
		};

	private:
		void DestroyRuntimeParts(World& world, Runtime& rt);
		// HotReload などで控えを失って残った部品を片付ける。
		void DestroyLeftoverParts(World& world);

		std::unordered_map<uint64_t, Runtime> m_runtime;
		bool m_leftoverChecked = false;
		// 重なった時のちらつき対策で、本体の見た目を広げているか（Play を止めたら戻す）。
		bool m_overlapNudgeApplied = false;
	};
}

void Register_sys_MoverMotiveFx(HotReload::HostContext& host, HotReload::SceneContext& scene);
