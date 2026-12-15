#pragma once

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <DirectXMath.h>

#include "Framework/Graphics/Geometry/Polygon.h"
#include "Framework/Graphics/Resources/Texture.h"

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 装置と、それが動かすオブジェクトをつなぐ。
//
// 同じEntityの cmp_SolarCell が日向でONになったら、つなぎ先の cmp_OffsetMover へ
// Move To End、OFFへ戻ったら Move To Start を出す。ノードは1本も要らない。
// cmp_SolarCell が無い Entity に付けた場合は常にONとして扱う（線の演出だけ欲しい時）。
//
// 見た目は2つ。
//   線    : 装置からつなぎ先までアーチ状の光の帯を引き、光の粒を装置→つなぎ先へ流す。
//           OFFは淡く遅く、ONは金色で速く、つなぎ先が動いている間はさらに速い。
//   オーラ: つなぎ先の cmp_ModelAura の明るさと色を、装置の状態に合わせて変える。
//           オーラ自体の設定（形・脈打ち）はそのまま使い、倍率と色寄せだけを実行時に掛ける。
//
// つなぎ先は Entity 名で指定する。名前で指した Entity に子があれば子もつなぐので、
// 親でまとめた壁をまとめて動かせる。
namespace ECS
{
struct cmp_DeviceLink final : public ECS::IComponent
{
	static constexpr int kMaxTargets = 16;
	static constexpr int kMinSegments = 4;
	static constexpr int kMaxSegments = 64;

	bool m_enabled = true;

	// ---- つなぎ先 ----
	// Entity 名。同名が複数あるときは最初の1つを使う。
	std::vector<std::string> m_targetNames;
	// 名前で指した Entity の子（孫以下も）をつなぐ。
	bool m_includeChildren = true;

	// ---- 動かし方 ----
	// ONで Move To End、OFFで Move To Start を、つなぎ先の cmp_OffsetMover へ出す。
	bool m_driveOffsetMover = true;
	// Play開始時にもう日向なら、最初から動かす。OFFなら「切り替わった瞬間」だけ動かす。
	bool m_applyStateOnStart = true;

	// ---- 線 ----
	bool m_showBeam = true;
	// Edit中も線を出す。配置合わせの時につながりが見える。
	bool m_showBeamInEditor = true;
	// 線の断面の濃淡。V方向（線の幅方向）の中心が濃い画像を使う。
	std::string m_texturePath = "Asset/Texture/MyGame/Effect/DeviceLinkBeam.png";
	DirectX::XMFLOAT4 m_offColor{ 0.45f, 0.72f, 1.00f, 0.55f };
	DirectX::XMFLOAT4 m_onColor{ 1.00f, 0.80f, 0.35f, 1.00f };
	// ON中に色へ掛ける明るさ。1より大きいとHDRで白く飛ぶ。
	float m_onBrightness = 2.2f;
	float m_coreWidth = 0.12f;
	float m_glowWidth = 0.70f;
	// 装置の原点から持ち上げる根元の高さ。
	float m_startHeight = 1.0f;
	// つなぎ先の中心（モデル境界の中心）からずらす高さ。
	float m_endHeightOffset = 0.0f;
	// 弦の真ん中でどれだけ持ち上げるか。地形に埋まらないようアーチにする。
	float m_arcHeight = 2.0f;
	int m_segments = 32;
	// 光の粒の間隔(m)と、1秒あたりに流れる粒の数。
	float m_pulseSpacing = 2.2f;
	float m_flowSpeed = 1.4f;
	// OFF中の流れの速さ（ONに対する倍率）。
	float m_offFlowScale = 0.3f;
	// つなぎ先が動いている間の流れの速さの倍率。
	float m_movingFlowScale = 2.2f;
	// ON/OFFの色が切り替わるまでの秒数。
	float m_switchSeconds = 0.45f;

	// ---- オーラ ----
	bool m_driveTargetAura = true;
	float m_auraOffScale = 0.55f;
	float m_auraOnScale = 1.6f;
	// つなぎ先が動いている間だけ上乗せする明るさ。
	float m_auraMovingBoost = 0.5f;
	// ON中はオーラの色を線のONの色へ寄せる。
	bool m_auraTintToOnColor = true;

	// ---- 実行時状態。保存しない。 ----
	struct RuntimeTarget
	{
		ECS::Entity entity{};
		// 光の粒の位置。速さが変わっても粒が飛ばないよう、位相を積んでいく。
		float flowPhase = 0.0f;
		bool moving = false;
		bool meshValid = false;
	};
	std::vector<RuntimeTarget> m_runtimeTargets;

	// GPUリソースは shared_ptr で持ち、消す時は OnBeforeDestroy から遅延解放へ渡す。
	// その場で解放すると、まだコマンドリストが参照している頂点バッファが消えて固まる。
	// m_runtimeBeams はつなぎ先の添字と同じ並び。つなぎ先が減っても縮めない。
	std::vector<std::shared_ptr<Polygon3D>> m_runtimeBeams;
	std::shared_ptr<Texture> m_runtimeTexture;
	std::string m_runtimeTexturePath;
	bool m_runtimeTextureFailed = false;

	std::string m_runtimeResolvedKey;
	float m_runtimeResolveTimer = 0.0f;
	// ゲーム側の状態。Play開始後、日向の判定が初めて返った時に立つ。
	bool m_runtimeInitialized = false;
	bool m_runtimeLastOn = false;
	// 見た目側の状態。Edit中は常にOFF。
	bool m_runtimeVisualOn = false;
	float m_runtimeOnBlend = 0.0f;
	// ONになった瞬間の閃き。1から0へ減っていく。
	float m_runtimeFlash = 0.0f;
	std::string m_runtimeStatus = "未初期化";
	// シーンに見つからなかったつなぎ先の名前。Inspector で赤く出す（名前の変更でつながりが切れた時に気付けるように）。
	std::vector<std::string> m_runtimeMissingNames;

	void Sanitize() noexcept
	{
		auto fix = [](float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		};
		auto fixColor = [&](DirectX::XMFLOAT4& c)
		{
			c.x = fix(c.x, 1.0f, 0.0f, 16.0f);
			c.y = fix(c.y, 1.0f, 0.0f, 16.0f);
			c.z = fix(c.z, 1.0f, 0.0f, 16.0f);
			c.w = fix(c.w, 1.0f, 0.0f, 1.0f);
		};

		if (m_targetNames.size() > static_cast<size_t>(kMaxTargets)) m_targetNames.resize(kMaxTargets);
		fixColor(m_offColor);
		fixColor(m_onColor);
		m_onBrightness = fix(m_onBrightness, 2.2f, 0.0f, 16.0f);
		m_coreWidth = fix(m_coreWidth, 0.12f, 0.0f, 4.0f);
		m_glowWidth = fix(m_glowWidth, 0.70f, 0.0f, 8.0f);
		m_startHeight = fix(m_startHeight, 1.0f, -20.0f, 20.0f);
		m_endHeightOffset = fix(m_endHeightOffset, 0.0f, -20.0f, 20.0f);
		m_arcHeight = fix(m_arcHeight, 2.0f, -20.0f, 50.0f);
		m_segments = std::clamp(m_segments, kMinSegments, kMaxSegments);
		m_pulseSpacing = fix(m_pulseSpacing, 2.2f, 0.1f, 50.0f);
		m_flowSpeed = fix(m_flowSpeed, 1.4f, 0.0f, 20.0f);
		m_offFlowScale = fix(m_offFlowScale, 0.3f, 0.0f, 4.0f);
		m_movingFlowScale = fix(m_movingFlowScale, 2.2f, 0.0f, 8.0f);
		m_switchSeconds = fix(m_switchSeconds, 0.45f, 0.0f, 5.0f);
		m_auraOffScale = fix(m_auraOffScale, 0.55f, 0.0f, 8.0f);
		m_auraOnScale = fix(m_auraOnScale, 1.6f, 0.0f, 8.0f);
		m_auraMovingBoost = fix(m_auraMovingBoost, 0.5f, 0.0f, 8.0f);
		m_runtimeOnBlend = fix(m_runtimeOnBlend, 0.0f, 0.0f, 1.0f);
		m_runtimeFlash = fix(m_runtimeFlash, 0.0f, 0.0f, 1.0f);
	}

	// GPUリソース（線のメッシュと画像）には触らない。解放は OnBeforeDestroy だけで行う。
	void ResetRuntime()
	{
		m_runtimeTargets.clear();
		m_runtimeResolvedKey.clear();
		m_runtimeResolveTimer = 0.0f;
		m_runtimeInitialized = false;
		m_runtimeLastOn = false;
		m_runtimeVisualOn = false;
		m_runtimeOnBlend = 0.0f;
		m_runtimeFlash = 0.0f;
		m_runtimeTextureFailed = false;
		m_runtimeStatus = "未初期化";
	}

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	// 実体は cmp_DeviceLink.cpp。つなぎ先の候補にシーンの Entity 名を並べるため。
	void ExposeToEditor() override;

	// 線のメッシュと画像を遅延解放へ渡し、つなぎ先のオーラへ掛けていた倍率を戻す。
	void OnBeforeDestroy(ECS::World& world, ECS::Entity entity) override;

private:
	static void LoadColor(const Json& json, const char* key, DirectX::XMFLOAT4& target)
	{
		const auto it = json.find(key);
		if (it == json.end() || !it->is_array() || it->size() < 4) return;
		for (size_t i = 0; i < 4; ++i)
		{
			if (!(*it)[i].is_number()) return;
		}
		target.x = (*it)[0].get<float>();
		target.y = (*it)[1].get<float>();
		target.z = (*it)[2].get<float>();
		target.w = (*it)[3].get<float>();
	}
};
} // namespace ECS

// 旧ソース互換: ホットリロードの登録キーは従来の文字列名を維持する。
using cmp_DeviceLink = ECS::cmp_DeviceLink;

void Register_cmp_DeviceLink(HotReload::HostContext& host, HotReload::SceneContext& scene);
