#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>

#include <DirectXMath.h>
#include <imgui.h>

#include "Framework/Runtime/RuntimeShadowQuery.h"
#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

// 日向に当たっている間だけONになるスイッチ。
//
// 判定は RuntimeShadowQuery を使う。描画がライティングで引いているシャドウマップを
// そのまま問い合わせるので、「見た目は日陰なのにON」のような食い違いが起きない。
// 遮蔽物になるのは描画されたメッシュなので、Colliderの有無にも左右されない。
// ただしGPUからの読み戻しなので結果は数フレーム遅れる。
// 扉の開閉のように秒単位で動くものには十分だが、即時性が要る用途には向かない。
//
// 判定点はEntityの位置を heightOffset だけ持ち上げた点と、その周りのリング。
// リングのうち何割が日向なら反応するかを requiredLitRatio で決める。
// 影の縁でぱたぱた切り替わらないよう、しきい値のヒステリシスとON/OFFの遅延を持たせている。
//
// ノードのつなぎ方:
//   このEntityへ cmp_NodeGraph を足し、"Solar Cell" の
//   SolarCell.On / Off / Changed をReceiveノードで受ける。
//   そのOUTへ Transform.MoveEntityTo などをつなげば、日が当たった時に扉が開く。
//   状態で分岐したいだけなら If Solar Cell On / Off ノードを使う。
namespace ECS
{
struct cmp_SolarCell final : public ECS::IComponent
{
	// 中心1点 + リング。RuntimeShadowQueryの1フレーム上限(64点)を分け合うので、
	// 増やしすぎるとPlayerや他のスイッチのぶんが足りなくなる。
	static constexpr int kMaxRingSamples = 8;
	static constexpr int kMaxSamples = kMaxRingSamples + 1;

	bool enabled = true;

	// ---- 判定点 ----
	// Entityの位置から持ち上げる高さ。0のままだと床に埋まった点を見てしまうことがある。
	float heightOffset = 0.60f;
	// 中心のまわりに置く点の数。0なら中心1点だけ。
	int ringSampleCount = 4;
	float sampleRadius = 0.50f;
	// 何割の点が日向ならONにするか。1.0で全点、0に近いほど1点でも当たれば反応する。
	float requiredLitRatio = 0.50f;

	// ---- 明るさのしきい値 ----
	// 可視率がこの値を超えたら「その点は日向」。1で完全な日向、0で完全な影。
	float litThreshold = 0.50f;
	// ONから戻る時にだけ余分に暗さを要求する。影の縁でのちらつき止め。
	float hysteresis = 0.08f;
	// 太陽以外で影を落とすライトも「日向」に数える。
	// 「日向」のギミックなので既定はOFF。松明で開く扉を作るならONにする。
	bool acceptOtherLights = false;

	// ---- シャドウマップの外にある判定点 ----
	// シャドウマップのカスケードはカメラの視界を包むように作られるので、
	// そこから外れた点には影の情報が無い。判定シェーダーはその時
	// 「不明」として返してくる（1=日向 ではない）。
	// そうした点だけ、判定方法をここで選んだものへ切り替える。
	enum class OffscreenMode : int
	{
		Raycast = 0,     // 太陽へ物理レイを飛ばす。Colliderを持つ物だけが遮蔽物になる。
		HoldLast = 1,    // 最後に判定できた結果を保つ。
		ShadowMap = 2,   // 何もしない（従来どおり。範囲外は日向になりやすい）。
	};
	int offscreenMode = static_cast<int>(OffscreenMode::Raycast);
	// 画面内でも物理レイを併用し、どちらかが遮られていれば日陰にする。
	// 画面外の物が落とす影がシャドウマップから漏れる場面向け。
	bool raycastAlsoOnScreen = false;
	float rayDistance = 120.0f;
	// 判定点からレイを始める距離。自分の足元の床に当たらないよう少し浮かせる。
	float rayStartOffset = 0.25f;
	// 旧データ互換用。判定可否はシェーダー側が結果へ載せて返すようになったため、現在は使用しない。
	float screenEdgeMargin = 0.03f;

	// ---- 夜 ----
	// 太陽が地平線より下ならOFFに倒す。
	bool treatNightAsShadow = true;
	float sunHeightThreshold = -0.03f;

	// ---- 応答 ----
	// 判定が変わってから実際に切り替わるまでの時間。0で即時。
	float turnOnDelaySeconds = 0.35f;
	float turnOffDelaySeconds = 0.35f;
	// 一度ONになったら日が陰っても戻らない。開いたままにする扉向け。
	bool latchOnce = false;

	// ---- 判定モード ----
	// false: 日向でON（既定） / true: 日陰でON。影を使う仕掛けはこちら。
	// 保存キーは互換のため "invert" のまま。ノードから実行中に切り替えられる。
	bool invert = false;

	// ---- 初期状態 ----
	enum class InitialState : int
	{
		FromDetection = 0, // 最初の判定結果から決める（従来どおり）。
		Sunlit = 1,        // 日向から始める。
		Shade = 2,         // 日陰から始める。
	};
	int initialState = static_cast<int>(InitialState::FromDetection);
	// 初期状態を指定した時、実際の日当たりが一度変わるまでその状態を保つ。
	// OFFなら、開始直後の判定が食い違っていれば遅延のあとで判定側へ切り替わる。
	bool holdInitialUntilChange = true;
	// Play開始直後の状態も1回信号として流す。
	// OFFなら「変わった瞬間」だけ流すので、開始時に扉が動かない。
	bool emitOnSceneStart = false;

	// ---- 見た目 ----
	// 同じEntityの cmp_ModelRenderer の色を、日向/日陰で塗り替える。
	// ON/OFFではなく日当たりで決めるので、判定モードを日陰でONにしても日向なら日向の色になる。
	// 保存キーは互換のため onColor=日向 / offColor=日陰 のまま。
	bool driveRendererColor = true;
	DirectX::XMFLOAT4 onColor{ 1.00f, 0.92f, 0.55f, 1.0f };
	DirectX::XMFLOAT4 offColor{ 0.35f, 0.38f, 0.45f, 1.0f };
	float colorBlendSeconds = 0.25f;

	// ---- エディター ----
	// Edit中にGame画面へ判定点を描く。日向/日陰を色で出す。
	bool showDebugGizmo = true;

	// ---- Runtime only. 保存しない。----
	bool runtimeOn = false;
	// 遅延を通す前の生の判定。
	bool runtimeRawOn = false;
	bool runtimeInitialized = false;
	bool runtimeLatched = false;
	// 判定結果がまだGPUから返ってきていない間はtrueにならない。
	bool runtimeResultValid = false;
	float runtimeLitRatio = 0.0f;
	float runtimeSunVisibility = 0.0f;
	float runtimeOtherVisibility = 0.0f;
	// 生の判定が今の状態と食い違っている時間。遅延の計測に使う。
	float runtimePendingSeconds = 0.0f;
	float runtimeColorBlend = 0.0f;
	int runtimeSampleCount = 0;
	std::array<DirectX::XMFLOAT3, kMaxSamples> runtimeSamplePositions{};
	std::array<bool, kMaxSamples> runtimeSampleLit{};
	// 初期状態の保持中。最初に見た日当たりから変わったら解除する。
	bool runtimeHoldActive = false;
	bool runtimeHoldBaselineValid = false;
	bool runtimeHoldBaselineLit = false;
	// 判定点のうち、シャドウマップに情報が無くて別の方法で判定した数。
	int runtimeOffscreenSampleCount = 0;
	std::array<bool, kMaxSamples> runtimeSampleOffscreen{};
	// その判定点で一度でも結果が出たか。「最後の結果を保持」の初回に使う。
	std::array<bool, kMaxSamples> runtimeSampleKnown{};


	// RuntimeShadowQuery の添字は「そのフレームで何番目に積んだか」で、結果は数フレーム遅れて届く。
	// Player など先に積む側の点数がフレームごとに変わると、今の添字で読むと別の点の結果になる。
	// そこでフレームごとに自分へ割り当てられた添字を覚え、結果が作られたフレームの添字で読む。
	static constexpr int kQueryHistoryFrames = 32;
	struct QueryHistoryEntry
	{
		uint64_t frameIndex = 0;
		int count = 0;
		bool valid = false;
		std::array<uint32_t, kMaxSamples> indices{};
	};
	std::array<QueryHistoryEntry, kQueryHistoryFrames> runtimeQueryHistory{};
	int runtimeQueryHistoryCursor = 0;
	// 直近の判定で、結果のフレームと添字を突き合わせられなかった回数。デバッグ表示用。
	int runtimeQueryMisalignedFrames = 0;

	OffscreenMode GetOffscreenMode() const
	{
		return static_cast<OffscreenMode>(std::clamp(offscreenMode, 0, 2));
	}

	InitialState GetInitialState() const
	{
		return static_cast<InitialState>(std::clamp(initialState, 0, 2));
	}

	// 今の状態が日向側か。ONの意味は判定モードで反転する。
	bool IsCurrentlySunlit() const { return runtimeOn != invert; }

	int RingSampleCountSafe() const { return std::clamp(ringSampleCount, 0, kMaxRingSamples); }
	int TotalSampleCount() const { return RingSampleCountSafe() + 1; }

	void Sanitize()
	{
		if (!std::isfinite(heightOffset)) heightOffset = 0.6f;
		heightOffset = std::clamp(heightOffset, -50.0f, 50.0f);
		ringSampleCount = std::clamp(ringSampleCount, 0, kMaxRingSamples);
		if (!std::isfinite(sampleRadius)) sampleRadius = 0.5f;
		sampleRadius = std::clamp(sampleRadius, 0.01f, 20.0f);
		if (!std::isfinite(requiredLitRatio)) requiredLitRatio = 0.5f;
		requiredLitRatio = std::clamp(requiredLitRatio, 0.0f, 1.0f);

		if (!std::isfinite(litThreshold)) litThreshold = 0.5f;
		litThreshold = std::clamp(litThreshold, 0.01f, 0.99f);
		if (!std::isfinite(hysteresis)) hysteresis = 0.0f;
		hysteresis = std::clamp(hysteresis, 0.0f, 0.5f);
		if (!std::isfinite(sunHeightThreshold)) sunHeightThreshold = -0.03f;
		sunHeightThreshold = std::clamp(sunHeightThreshold, -0.25f, 0.15f);

		if (!std::isfinite(turnOnDelaySeconds)) turnOnDelaySeconds = 0.0f;
		turnOnDelaySeconds = std::clamp(turnOnDelaySeconds, 0.0f, 30.0f);
		if (!std::isfinite(turnOffDelaySeconds)) turnOffDelaySeconds = 0.0f;
		turnOffDelaySeconds = std::clamp(turnOffDelaySeconds, 0.0f, 30.0f);

		if (!std::isfinite(colorBlendSeconds)) colorBlendSeconds = 0.0f;
		colorBlendSeconds = std::clamp(colorBlendSeconds, 0.0f, 10.0f);
		runtimeColorBlend = std::clamp(runtimeColorBlend, 0.0f, 1.0f);
		runtimeSampleCount = std::clamp(runtimeSampleCount, 0, kMaxSamples);
		initialState = std::clamp(initialState, 0, 2);
		offscreenMode = std::clamp(offscreenMode, 0, 2);
		if (!std::isfinite(rayDistance)) rayDistance = 120.0f;
		rayDistance = std::clamp(rayDistance, 1.0f, 2000.0f);
		if (!std::isfinite(rayStartOffset)) rayStartOffset = 0.25f;
		rayStartOffset = std::clamp(rayStartOffset, 0.0f, 5.0f);
		if (!std::isfinite(screenEdgeMargin)) screenEdgeMargin = 0.03f;
		screenEdgeMargin = std::clamp(screenEdgeMargin, 0.0f, 0.5f);
	}

	void ResetRuntime()
	{
		runtimeOn = false;
		runtimeRawOn = false;
		runtimeInitialized = false;
		runtimeLatched = false;
		runtimeResultValid = false;
		runtimeLitRatio = 0.0f;
		runtimeSunVisibility = 0.0f;
		runtimeOtherVisibility = 0.0f;
		runtimePendingSeconds = 0.0f;
		runtimeColorBlend = 0.0f;
		runtimeSampleCount = 0;
		runtimeSamplePositions.fill(DirectX::XMFLOAT3{ 0.0f, 0.0f, 0.0f });
		runtimeSampleLit.fill(false);
		runtimeHoldActive = false;
		runtimeHoldBaselineValid = false;
		runtimeHoldBaselineLit = false;
		runtimeOffscreenSampleCount = 0;
		runtimeSampleOffscreen.fill(false);
		runtimeSampleKnown.fill(false);
		for (auto& entry : runtimeQueryHistory) entry = QueryHistoryEntry{};
		runtimeQueryHistoryCursor = 0;
		runtimeQueryMisalignedFrames = 0;
	}

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void ExposeToEditor() override;

private:
	static void LoadColor(const Json& json, const char* key, DirectX::XMFLOAT4& target)
	{
		const auto it = json.find(key);
		if (it == json.end() || !it->is_array() || it->size() < 4) return;
		target.x = (*it)[0].get<float>();
		target.y = (*it)[1].get<float>();
		target.z = (*it)[2].get<float>();
		target.w = (*it)[3].get<float>();
	}
};
} // namespace ECS

// 旧ソース互換: ホットリロードの登録キーは従来の文字列名を維持する。
using cmp_SolarCell = ECS::cmp_SolarCell;

void Register_cmp_SolarCell(HotReload::HostContext& host, HotReload::SceneContext& scene);
