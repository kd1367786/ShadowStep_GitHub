#pragma once

#include <algorithm>
#include <cmath>
#include <string>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 時の足場。早送り中だけ（または巻き戻し中だけ）現れて乗れる足場。
//
//   ふだん        : 点線の枠のモデルだけが見える。乗れない（Collider OFF）
//   その時間操作中 : 実体のモデルに替わり、ふくらんで現れて乗れる。色は 早送り=オレンジ / 巻き戻し=青
//   操作をやめた時 : 少しの間だけ点滅して残り、消える（乗っていたら落ちる）
//
// 1つの Entity で完結する。Add Component で追加すると、Collider（Box）とモデルも付く。
// 実体と枠は同じ cmp_ModelRenderer のモデルを差し替えて見せる。
// 標準の実体モデルなら、Play 中は中央の矢印だけを子 Entity（保存しない・Play 終了で消す）に分けて描く。
namespace ECS
{
struct cmp_TimePhasePlatform final : public ECS::IComponent
{
	enum class Phase : int
	{
		FastForward = 0,
		Rewind = 1,
	};

	static constexpr const char* kFastForwardSolidModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_FF_Body.gltf";
	static constexpr const char* kFastForwardFrameModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_FF_Frame.gltf";
	static constexpr const char* kRewindSolidModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_RW_Body.gltf";
	static constexpr const char* kRewindFrameModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_RW_Frame.gltf";
	// 標準の実体モデル（*_Body）を2つに分けたもの。Play 中はこちらで描く。
	//   *_Base  : 矢印なしの本体（天面・外殻・発光線・四隅の目印）。部品の数と順番は Body と同じ。
	//   *_Arrow : 天面中央の矢印と円だけ。実行時だけ作る子 Entity で描き、これだけを見る人へ回す。
	// Body はエディタでの表示と、ステージ JSON の保存値としてそのまま使う。
	static constexpr const char* kFastForwardBaseModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_FF_Base.gltf";
	static constexpr const char* kFastForwardArrowModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_FF_Arrow.gltf";
	static constexpr const char* kRewindBaseModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_RW_Base.gltf";
	static constexpr const char* kRewindArrowModel = "Asset/Model/MyGame/オブジェクト/時の足場/TimePlatform_RW_Arrow.gltf";

	bool m_enabled = true;
	// どの時間操作の間だけ現れるか。
	int m_phase = static_cast<int>(Phase::FastForward);
	// 現れる時にふくらむ秒数。
	float m_appearSeconds = 0.22f;
	// 時間操作をやめた後、点滅しながら残る秒数。乗っている Player が逃げる猶予。
	float m_graceSeconds = 0.5f;
	// 乗れる間 / 乗れない間のモデル。「現れる時」を変えると、その色の標準モデルへ自動で替わる。
	std::string m_solidModelPath = kFastForwardSolidModel;
	std::string m_frameModelPath = kFastForwardFrameModel;

	// ---- 見る人へ向ける ----
	// 天面の時計の針（矢印）は、早送りモデルでローカル +X、巻き戻しモデルでローカル -X を指している。
	// 置いた向きのままだと、裏から見た時に早送りの矢印が「左」を指して巻き戻しと見分けられない。
	// ONなら中央の矢印と円（*_Arrow モデル）だけを Y 軸で回し、ローカル +X を常に見る人の右へ向ける。
	// こうすると、どこから見ても 早送り=右向き / 巻き戻し=左向き、中央の文字盤も正しい向きで読める。
	// 床の本体（見た目・当たり判定）は置いた向きのまま回さない。
	// 標準の実体モデル以外を使う足場は矢印を分けられないので、モデル全体を置いた向きのまま見せる。
	//
	// 既定はカメラ基準。カメラの右軸へ常に追従し、画面上で 早送り=右 / 巻き戻し=左 を指し続ける。
	enum class ViewerReference : int
	{
		Camera = 0,  // 画面に映る向き（プレイヤーが実際に見ている向き）
		Player = 1,  // プレイヤーの位置から見た向き
	};
	bool m_faceViewer = true;
	int m_viewerReference = static_cast<int>(ViewerReference::Camera);
	// 乗れる間は向きを止める。既定 OFF: 乗れる間も見る人を追い続ける。
	bool m_holdFacingWhileSolid = false;
	// 既定は OFF: 滑らかに回り続け、矢印は常に見る人の真横を向く。
	// ON なら 90 度ずつ回す。矢印が常に四角い床の辺と平行になる。
	bool m_snapQuarterTurns = false;
	// 向きを変える時の速さ（大きいほど速い）。
	float m_turnSharpness = 12.0f;

	// ---- Editor（保存しない） ----
	// Inspector でモデルが変わった時、System が cmp_ModelRenderer へ反映する。
	bool m_editorApplyModelRequest = false;

	// ---- 実行時（保存しない） ----
	bool m_runtimeInitialized = false;
	bool m_runtimeSolid = false;
	float m_runtimeAppear = 0.0f;      // 現れてからの秒数
	float m_runtimeGrace = 0.0f;       // 残りの猶予
	// 見る人へ向ける回転（置いた向きからの差、ラジアン）。表示中の値と目標。
	bool m_runtimeFacingInitialized = false;
	float m_runtimeFacingYaw = 0.0f;
	float m_runtimeFacingTargetYaw = 0.0f;
	int m_runtimeFacingQuarter = 0;    // 90度単位で回す時の、今の段（0..3）
	std::string m_runtimeStatus = "未初期化";

	Phase GetPhase() const noexcept { return m_phase == 1 ? Phase::Rewind : Phase::FastForward; }

	static const char* DefaultSolidModel(int phase) noexcept { return phase == 1 ? kRewindSolidModel : kFastForwardSolidModel; }
	static const char* DefaultFrameModel(int phase) noexcept { return phase == 1 ? kRewindFrameModel : kFastForwardFrameModel; }

	void SanitizeValues() noexcept
	{
		auto fix = [](float v, float fallback, float lo, float hi)
		{
			if (!std::isfinite(v)) v = fallback;
			return std::clamp(v, lo, hi);
		};
		m_phase = std::clamp(m_phase, 0, 1);
		m_appearSeconds = fix(m_appearSeconds, 0.22f, 0.0f, 3.0f);
		m_graceSeconds = fix(m_graceSeconds, 0.5f, 0.0f, 5.0f);
		m_viewerReference = std::clamp(m_viewerReference, 0, 1);
		m_turnSharpness = fix(m_turnSharpness, 12.0f, 0.5f, 60.0f);
	}

	ViewerReference GetViewerReference() const noexcept
	{
		return m_viewerReference == 1 ? ViewerReference::Player : ViewerReference::Camera;
	}

	void ResetRuntimeState() noexcept
	{
		m_runtimeInitialized = false;
		m_runtimeSolid = false;
		m_runtimeAppear = 0.0f;
		m_runtimeGrace = 0.0f;
		m_runtimeFacingInitialized = false;
		m_runtimeFacingYaw = 0.0f;
		m_runtimeFacingTargetYaw = 0.0f;
		m_runtimeFacingQuarter = 0;
		m_runtimeStatus = "未初期化";
	}

	void ExposeToEditor() override;
	void SaveData(Json& json) const override;
	void LoadData(const Json& json) override;
};
} // namespace ECS

// 旧コード向けの型名。保存データ・HotReload登録キーは変更しません。
using cmp_TimePhasePlatform = ECS::cmp_TimePhasePlatform;

void Register_cmp_TimePhasePlatform(HotReload::HostContext& host, HotReload::SceneContext& scene);
