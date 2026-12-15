#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <DirectXMath.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Graphics/Geometry/Polygon.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Shader/ShaderPhase.h"

#include "Framework/ECS/ECSWorld.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"

#include "Scr/Game/Gimmick/cmp_ChainUnlockZone.h"

// モデルを包む「鎖」の箱。鍵を持ったプレイヤーが解放ゾーンに入ると外れる。
//
// 箱は同じEntityの cmp_ModelRenderer のローカルAABBから作る。
// 板ポリを手で6枚並べる必要はなく、モデルを差し替えても大きさが自動で追従する。
// 各面には同じ2D画像を貼る。画像は面の実寸に合わせてタイルさせるので、
// 細長い柱でも鎖が引き伸ばされない。
//
// 外れる条件は「Key Id が一致する鍵を持ったプレイヤーが、解放ゾーン（cmp_ChainUnlockZone）の円に入る」。
// 鎖へ近づくだけでは外れない。ゾーンが無い鎖は、鍵を持っていても外れない
// （予備として、鎖の手前に円を自動で出す Auto Unlock Spot を ON にもできる）。
// 外れたら Unlocked を発火するので、cmp_OffsetMover の Move To End へつなげば
// 扉が開く。鎖そのものは当たり判定を持たないため、通せんぼしたい場合は
// 対象側の cmp_Collider を Unlock 時に切る（Disable Target Collider）。
namespace ECS
{
struct cmp_ChainLock final : public ECS::IComponent
{
	enum class State : int
	{
		Locked = 0,
		Unlocking = 1,  // 消えていく途中。
		Unlocked = 2,
	};

	bool m_enabled = true;

	// ---- 鍵 ----
	// 空ならどの鍵でも外せる。
	std::string m_requiredKeyId;
	// 旧方式（鎖へ近づくと外れる）の設定。今は判定に使わない。古いシーンの値を消さないために読み書きだけ残す。
	float m_unlockRadius = 2.20f;
	float m_unlockHeightOffset = 0.60f;
	bool m_useBoxDistance = true;
	// 鍵を持っていなくてもゾーンに入れば外れる。演出確認用。
	bool m_unlockWithoutKey = false;
	// 同じ文字を入れた鎖はまとめて外れる。門を2枚に分けても鍵1本で開く。空なら単独。
	std::string m_groupId;

	// ---- 解除スポット（自動） ----
	// ゾーンの置き忘れ用の予備。ON にすると、解放ゾーンを置いていない鎖の足元に緑の円を自動で出す。
	// 円は鎖の箱の面のすぐ外に出るので「近づいたら外れた」に見えやすい。既定は OFF。
	// OFF でゾーンも無い鎖は外れない（ノードの Unlock Chain や連動グループでは外れる）。
	bool m_autoUnlockSpot = false;
	float m_autoUnlockSpotRadius = 1.30f;

	// ---- 箱の大きさ ----
	// ONなら cmp_ModelRenderer の境界から自動で合わせる。
	bool m_autoFitFromModel = true;
	// 自動サイズに足す余白。モデルの表面と鎖が重なってちらつくのを防ぐ。
	float m_padding = 0.06f;
	// 自動サイズを使わない時の半サイズ。
	DirectX::XMFLOAT3 m_manualHalfExtents{ 0.5f, 0.5f, 0.5f };
	DirectX::XMFLOAT3 m_centerOffset{ 0.0f, 0.0f, 0.0f };

	// ---- 見た目 ----
	std::string m_texturePath;
	DirectX::XMFLOAT4 m_color{ 1.0f, 1.0f, 1.0f, 1.0f };
	// ONなら、Required Key Id と同じ Id の鍵（cmp_KeyItem の「鍵の色」）の色で鎖を塗る。
	// どの鍵で開くかが色で分かる。Id が空、または合う鍵が無ければ上の色のまま。
	bool m_useKeyColor = true;
	DrawPhase3D m_drawPhase = DrawPhase3D::Unlit;
	// 画像を面の実寸に合わせて繰り返す。1mあたり何回貼るか。
	bool m_tileByWorldSize = true;
	float m_tilesPerMeter = 1.0f;
	// 外れる演出の秒数。この間に箱が縮んで消える。
	float m_unlockSeconds = 0.45f;
	// 外れた瞬間に、箱の残像を外へ広げて弾けたように見せる。
	bool m_burstOnUnlock = true;
	// 鍵が足りないまま近づいた時に、鎖を短く揺らして「まだ外れない」と示す。
	bool m_shakeWhenKeyMissing = true;
	// 施錠中はゆっくり明滅させる。止まった飾りではなく「今ロックされている」と分かる。
	bool m_lockedPulse = true;
	float m_lockedPulseHz = 0.55f;
	float m_lockedPulseDepth = 0.30f;
	// 外れた瞬間に対象の cmp_Collider を無効化する。鎖で通せんぼしていた時に使う。
	bool m_disableTargetColliderOnUnlock = false;
	// 外れた時に、同じ Entity の cmp_ModelAura を消す。
	// 施錠中だけオーラを光らせて「鍵が要る物」と示し、外れたら普通のオブジェクトへ戻す。
	bool m_disableTargetAuraOnUnlock = true;
	// 外れ終わったら、同じ Entity の cmp_OffsetMover を動かす。
	// 「鎖が外れたら扉が開く」はほぼ必ず要るので、ノードを引かなくても動くようにしてある。
	bool m_moveTargetOnUnlock = true;
	// 施錠中は、同じ Entity のギミックを止める。
	// 日向スイッチ（cmp_SolarCell）は OFF のまま、cmp_OffsetMover / cmp_MovingWall は動かず、
	// 時間で変わる物（cmp_TreeGrowth）は時間を進めても変わらない。
	// 鎖が消え終わった時点から普段どおり動き出す。
	bool m_freezeGimmicksWhileLocked = true;

	// ---- 合図で鳴らすもの ----
	// 同じ Entity の cmp_EffectEmitter / cmp_SoundEmitter にある Cue 名。空なら鳴らさない。
	std::string m_unlockEffectCue;
	std::string m_unlockSoundCue;
	// 外れ終わった時（扉が動き出す時）に鳴らす方。
	std::string m_openEffectCue;
	std::string m_openSoundCue;

	// ---- 実行時状態。保存しない。 ----
	int m_runtimeState = static_cast<int>(State::Locked);
	float m_runtimeUnlockTimer = 0.0f;
	// 0..1。1で完全に見えている。演出中に落ちていく。
	float m_runtimeVisibility = 1.0f;
	bool m_runtimePlayerNear = false;
	bool m_runtimeKeyReady = false;
	bool m_runtimeUnlockedThisFrame = false;
	bool m_runtimeLockedThisFrame = false;
	bool m_runtimePlayerNearEnteredThisFrame = false;
	// 鍵が足りない時の揺れの残り秒数。
	float m_runtimeShakeTimer = 0.0f;
	// 明滅用の時間。
	float m_runtimeTimeSeconds = 0.0f;
	// 解決済みの箱の半サイズと中心（ローカル）。
	DirectX::XMFLOAT3 m_runtimeHalfExtents{ 0.5f, 0.5f, 0.5f };
	DirectX::XMFLOAT3 m_runtimeCenter{ 0.0f, 0.0f, 0.0f };
	// Entity のワールドスケール。タイル数を実寸で決めるために使う。
	// これを見ないと、Yだけ2倍にした壁で鎖が縦に伸びる。
	DirectX::XMFLOAT3 m_runtimeWorldScale{ 1.0f, 1.0f, 1.0f };
	std::string m_runtimeStatus = "施錠中";
	// 「鍵の色に合わせる」で見つけた鍵の色。System が毎フレーム解決する。
	bool m_runtimeHasKeyColor = false;
	DirectX::XMFLOAT3 m_runtimeKeyColor{ 1.0f, 1.0f, 1.0f };
	// この鎖を対象にした解放ゾーン（cmp_ChainUnlockZone）の数。System が毎フレーム数え直す。
	// 1つ以上あれば「ゾーンに入った時だけ外れる」になり、鎖へ近づくだけでは外れない。
	// 鍵を使う場所がゾーンの円ではっきり見えるようにするため。
	int m_runtimeUnlockZoneCount = 0;
	// 自動の解除スポット。ゾーンを置いていない時だけ使う（判定・描画は ChainUnlockZoneLogic）。
	// 連動グループの鎖は、グループの先頭の1本だけが円を出し（Host）、残りはその円に任せる。
	bool m_runtimeAutoSpotHost = false;
	bool m_runtimeAutoSpotByGroup = false;
	// 円の判定・演出はゾーンと同じ処理をそのまま使うので、ゾーンの値を1つ持っておく。
	cmp_ChainUnlockZone m_runtimeAutoSpot;
	DirectX::XMFLOAT3 m_runtimeAutoSpotCenter{ 0.0f, 0.0f, 0.0f };
	// Play 中は最初に決めた場所に固定する（鍵を拾うと基準の位置が動くため）。
	bool m_runtimeAutoSpotPlaced = false;

	bool UsesAutoSpot() const noexcept { return m_runtimeAutoSpotHost || m_runtimeAutoSpotByGroup; }
	// ゾーン（置いたもの・自動のどちらか）の円に入った時だけ外れる鎖か。
	bool IsZoneControlled() const noexcept { return m_runtimeUnlockZoneCount > 0 || UsesAutoSpot(); }

	// 鍵が足りない時に揺らす秒数。描画側の減衰もこの値を基準にする。
	static constexpr float kKeyMissingShakeSeconds = 0.45f;
	// 「まだ外れない」を伝える揺れを始める。設定で切ってあれば何もしない。
	void RequestKeyMissingShake() noexcept
	{
		if (m_shakeWhenKeyMissing) m_runtimeShakeTimer = kKeyMissingShakeSeconds;
	}

	// 実際に塗る色。アルファは鎖側の設定を使う。
	DirectX::XMFLOAT4 ResolvedColor() const noexcept
	{
		if (!m_useKeyColor || !m_runtimeHasKeyColor) return m_color;
		return { m_runtimeKeyColor.x, m_runtimeKeyColor.y, m_runtimeKeyColor.z, m_color.w };
	}

	// 描画キャッシュ。保存しない。
	//
	// GPUリソースは shared_ptr で持つ。Component や Entity を消した瞬間に
	// 頂点バッファを解放すると、まだコマンドリストが参照している最中に消えることがあり、
	// その後の Fence 待ちで固まる。破棄は OnBeforeDestroy から Dx12Device の
	// 遅延解放（GPUが使い終わってから解放）へ渡す。
	std::shared_ptr<Polygon3D> m_polygon = std::make_shared<Polygon3D>();
	std::shared_ptr<Texture> m_texture{};
	bool m_meshDirty = true;
	bool m_textureDirty = true;
	bool m_editorLastTextureLoadFailed = false;
	// メッシュを作った時の形。ここが変わった時だけ作り直す。
	DirectX::XMFLOAT3 m_builtHalfExtents{ 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT3 m_builtCenter{ 0.0f, 0.0f, 0.0f };
	DirectX::XMFLOAT3 m_builtWorldScale{ 0.0f, 0.0f, 0.0f };
	float m_builtTilesPerMeter = -1.0f;

	State GetState() const noexcept { return static_cast<State>(std::clamp(m_runtimeState, 0, 2)); }
	bool IsLocked() const noexcept { return GetState() == State::Locked; }
	bool IsUnlocked() const noexcept { return GetState() == State::Unlocked; }
	// 解除演出の間もまだ止めておく。鎖が消え終わってから動き出す。
	bool FreezesGimmicks() const noexcept
	{
		return m_enabled && m_freezeGimmicksWhileLocked && !IsUnlocked();
	}
	// 各ギミックの System から呼ぶ。同じ Entity に止める設定の鎖が掛かっていれば true。
	static bool IsGimmickFrozen(ECS::World& world, ECS::Entity entity)
	{
		const auto* chain = world.Get<cmp_ChainLock>(entity);
		return chain && chain->FreezesGimmicks();
	}
	bool HasPhase(DrawPhase3D phase) const
	{
		return (m_drawPhase & phase) != DrawPhase3D::None;
	}

	void Unlock()
	{
		if (GetState() != State::Locked) return;
		m_runtimeState = static_cast<int>(State::Unlocking);
		m_runtimeUnlockTimer = 0.0f;
		m_runtimeUnlockedThisFrame = true;
		m_runtimeStatus = "解除中";
	}

	void UnlockImmediate()
	{
		m_runtimeState = static_cast<int>(State::Unlocked);
		m_runtimeUnlockTimer = 0.0f;
		m_runtimeVisibility = 0.0f;
		m_runtimeStatus = "解除済み";
	}

	void Lock()
	{
		m_runtimeState = static_cast<int>(State::Locked);
		m_runtimeUnlockTimer = 0.0f;
		m_runtimeVisibility = 1.0f;
		m_runtimeLockedThisFrame = true;
		m_runtimeStatus = "施錠中";
	}

	static std::string NormalizeSlashes(std::string s)
	{
		return StringUtil::NormalizeSlashesCopy(s);
	}

	static bool IsSupportedTexturePath(const std::string& p)
	{
		std::string s = StringUtil::ToLowerAsciiCopy(NormalizeSlashes(p));
		const size_t dot = s.find_last_of('.');
		if (dot == std::string::npos) return false;
		const std::string ext = s.substr(dot);
		return (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
				ext == ".bmp" || ext == ".tga" || ext == ".dds" ||
				ext == ".tif" || ext == ".tiff");
	}

	bool LoadTextureFromPath(const std::string& inPath)
	{
		try
		{
			const std::string normalized = NormalizeSlashes(inPath);
			if (!IsSupportedTexturePath(normalized))
			{
				m_editorLastTextureLoadFailed = true;
				m_texture.reset();
				if (m_polygon) m_polygon->SetExternalTexture(nullptr);
				m_textureDirty = false;
				return false;
			}

			auto tex = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(normalized));
			if (!tex)
			{
				m_editorLastTextureLoadFailed = true;
				m_texture.reset();
				if (m_polygon) m_polygon->SetExternalTexture(nullptr);
				m_textureDirty = false;
				return false;
			}

			m_texture = tex;
			m_texturePath = normalized;
			if (m_polygon) m_polygon->SetExternalTexture(m_texture.get());
			m_editorLastTextureLoadFailed = false;
			m_textureDirty = false;
			return true;
		}
		catch (...)
		{
			m_editorLastTextureLoadFailed = true;
			m_texture.reset();
			m_textureDirty = false;
			return false;
		}
	}

	// 6面のボックスを作る。面ごとに同じ画像を貼り、UVは面の実寸から決める。
	// 立方体でなくても画像の縦横比が崩れないようにするため、面ごとにUVを計算する。
	bool EnsureMeshBuilt()
	{
		const bool sameShape =
			std::fabs(m_builtHalfExtents.x - m_runtimeHalfExtents.x) < 1.0e-4f &&
			std::fabs(m_builtHalfExtents.y - m_runtimeHalfExtents.y) < 1.0e-4f &&
			std::fabs(m_builtHalfExtents.z - m_runtimeHalfExtents.z) < 1.0e-4f &&
			std::fabs(m_builtCenter.x - m_runtimeCenter.x) < 1.0e-4f &&
			std::fabs(m_builtCenter.y - m_runtimeCenter.y) < 1.0e-4f &&
			std::fabs(m_builtCenter.z - m_runtimeCenter.z) < 1.0e-4f &&
			std::fabs(m_builtWorldScale.x - m_runtimeWorldScale.x) < 1.0e-4f &&
			std::fabs(m_builtWorldScale.y - m_runtimeWorldScale.y) < 1.0e-4f &&
			std::fabs(m_builtWorldScale.z - m_runtimeWorldScale.z) < 1.0e-4f &&
			std::fabs(m_builtTilesPerMeter - EffectiveTilesPerMeter()) < 1.0e-4f;

		// 遅延解放へ渡した後に描画要求が来ても、作り直して続けられるようにする。
		if (!m_polygon) m_polygon = std::make_shared<Polygon3D>();

		if (!m_meshDirty && sameShape && m_polygon->HasCustomMesh()) return true;

		std::vector<SimpleVertex> vertices;
		std::vector<uint32_t> indices;
		BuildBoxMesh(vertices, indices);
		if (vertices.empty() || indices.empty()) return false;

		if (!m_polygon->CreateCustomMesh(vertices, indices)) return false;

		m_builtHalfExtents = m_runtimeHalfExtents;
		m_builtCenter = m_runtimeCenter;
		m_builtWorldScale = m_runtimeWorldScale;
		m_builtTilesPerMeter = EffectiveTilesPerMeter();
		m_meshDirty = false;
		return true;
	}

	float EffectiveTilesPerMeter() const noexcept
	{
		if (!m_tileByWorldSize) return 0.0f;   // 0 = 面いっぱいに1枚貼る。
		return (std::max)(m_tilesPerMeter, 0.01f);
	}

	void SanitizeValues() noexcept
	{
		auto fix = [](float value, float fallback, float lo, float hi)
		{
			if (!std::isfinite(value)) value = fallback;
			return std::clamp(value, lo, hi);
		};
		m_unlockRadius = fix(m_unlockRadius, 2.2f, 0.05f, 100.0f);
		m_unlockHeightOffset = fix(m_unlockHeightOffset, 0.6f, -20.0f, 20.0f);
		m_padding = fix(m_padding, 0.06f, -1.0f, 10.0f);
		m_manualHalfExtents.x = fix(m_manualHalfExtents.x, 0.5f, 0.01f, 500.0f);
		m_manualHalfExtents.y = fix(m_manualHalfExtents.y, 0.5f, 0.01f, 500.0f);
		m_manualHalfExtents.z = fix(m_manualHalfExtents.z, 0.5f, 0.01f, 500.0f);
		m_centerOffset.x = fix(m_centerOffset.x, 0.0f, -500.0f, 500.0f);
		m_centerOffset.y = fix(m_centerOffset.y, 0.0f, -500.0f, 500.0f);
		m_centerOffset.z = fix(m_centerOffset.z, 0.0f, -500.0f, 500.0f);
		m_autoUnlockSpotRadius = fix(m_autoUnlockSpotRadius, 1.3f, 0.3f, 10.0f);
		m_tilesPerMeter = fix(m_tilesPerMeter, 1.0f, 0.01f, 64.0f);
		m_unlockSeconds = fix(m_unlockSeconds, 0.45f, 0.0f, 30.0f);
		m_runtimeShakeTimer = fix(m_runtimeShakeTimer, 0.0f, 0.0f, 10.0f);
		m_lockedPulseHz = fix(m_lockedPulseHz, 0.55f, 0.0f, 20.0f);
		m_lockedPulseDepth = fix(m_lockedPulseDepth, 0.30f, 0.0f, 1.0f);
		if (!std::isfinite(m_runtimeTimeSeconds)) m_runtimeTimeSeconds = 0.0f;
		m_runtimeState = std::clamp(m_runtimeState, 0, 2);
		m_runtimeVisibility = fix(m_runtimeVisibility, 1.0f, 0.0f, 1.0f);
	}

	void ResetRuntime() noexcept
	{
		m_runtimeState = static_cast<int>(State::Locked);
		m_runtimeUnlockTimer = 0.0f;
		m_runtimeVisibility = 1.0f;
		m_runtimePlayerNear = false;
		m_runtimeKeyReady = false;
		m_runtimeUnlockedThisFrame = false;
		m_runtimeLockedThisFrame = false;
		m_runtimePlayerNearEnteredThisFrame = false;
		m_runtimeShakeTimer = 0.0f;
		m_runtimeTimeSeconds = 0.0f;
		m_runtimeStatus = "施錠中";
		m_runtimeAutoSpot.ResetRuntime();
		m_runtimeAutoSpotPlaced = false;
		m_meshDirty = true;
	}

	// Component / Entity を消す直前に呼ばれる。
	// ここで GPU リソースを遅延解放へ移し、Storage の swap-delete が
	// その場で解放してしまわないようにする。実体は cmp_ChainLock.cpp。
	void OnBeforeDestroy(ECS::World& world, ECS::Entity entity) override;

	void SaveData(Json& json) const override;

	void LoadData(const Json& json) override;

	void ExposeToEditor() override;

private:
	static void LoadVec3(const Json& json, const char* key, DirectX::XMFLOAT3& out)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
		out.x = json[key][0].get<float>();
		out.y = json[key][1].get<float>();
		out.z = json[key][2].get<float>();
	}

	void BuildBoxMesh(std::vector<SimpleVertex>& outVertices, std::vector<uint32_t>& outIndices) const
	{
		outVertices.clear();
		outIndices.clear();

		const float hx = (std::max)(m_runtimeHalfExtents.x, 0.001f);
		const float hy = (std::max)(m_runtimeHalfExtents.y, 0.001f);
		const float hz = (std::max)(m_runtimeHalfExtents.z, 0.001f);
		const DirectX::XMFLOAT3 c = m_runtimeCenter;
		const float tiles = EffectiveTilesPerMeter();

		// 面ごとに 法線 / 面内の右方向 / 面内の上方向 と、その半サイズ。
		struct Face
		{
			DirectX::XMFLOAT3 normal;
			DirectX::XMFLOAT3 right;
			DirectX::XMFLOAT3 up;
			float halfRight;
			float halfUp;
			float offset;
		};
		const Face faces[6] = {
			{ {  0,  0,  1 }, {  1, 0, 0 }, { 0, 1, 0 }, hx, hy, hz },   // +Z
			{ {  0,  0, -1 }, { -1, 0, 0 }, { 0, 1, 0 }, hx, hy, hz },   // -Z
			{ {  1,  0,  0 }, { 0, 0, -1 }, { 0, 1, 0 }, hz, hy, hx },   // +X
			{ { -1,  0,  0 }, { 0, 0,  1 }, { 0, 1, 0 }, hz, hy, hx },   // -X
			{ {  0,  1,  0 }, { 1, 0,  0 }, { 0, 0, -1 }, hx, hz, hy },  // +Y
			{ {  0, -1,  0 }, { 1, 0,  0 }, { 0, 0,  1 }, hx, hz, hy },  // -Y
		};

		// 面の中で「右」「上」に当たる軸のワールドスケール。
		// メッシュはローカルで作るので、ここで実寸へ直してからタイル数を出さないと、
		// Yだけ2倍にした壁などで鎖が引き伸ばされる。
		const float scaleAxis[3] = {
			(std::max)(std::fabs(m_runtimeWorldScale.x), 1.0e-3f),
			(std::max)(std::fabs(m_runtimeWorldScale.y), 1.0e-3f),
			(std::max)(std::fabs(m_runtimeWorldScale.z), 1.0e-3f),
		};
		const float faceRightScale[6] = { scaleAxis[0], scaleAxis[0], scaleAxis[2], scaleAxis[2], scaleAxis[0], scaleAxis[0] };
		const float faceUpScale[6] = { scaleAxis[1], scaleAxis[1], scaleAxis[1], scaleAxis[1], scaleAxis[2], scaleAxis[2] };
		int faceIndex = -1;

		outVertices.reserve(24);
		outIndices.reserve(36);

		for (const Face& f : faces)
		{
			const uint32_t base = static_cast<uint32_t>(outVertices.size());
			++faceIndex;

			// タイル指定があれば面の実寸から回数を出す。0なら面いっぱいに1枚。
			const float uRepeat = (tiles > 0.0f)
				? (std::max)(f.halfRight * 2.0f * faceRightScale[faceIndex] * tiles, 0.01f) : 1.0f;
			const float vRepeat = (tiles > 0.0f)
				? (std::max)(f.halfUp * 2.0f * faceUpScale[faceIndex] * tiles, 0.01f) : 1.0f;

			// 面の四隅。(-1,-1) (1,-1) (1,1) (-1,1) の順。
			const float signsU[4] = { -1.0f, 1.0f, 1.0f, -1.0f };
			const float signsV[4] = { -1.0f, -1.0f, 1.0f, 1.0f };

			for (int i = 0; i < 4; ++i)
			{
				SimpleVertex v{};
				v.position = DirectX::XMFLOAT3(
					c.x + f.normal.x * f.offset + f.right.x * (f.halfRight * signsU[i]) + f.up.x * (f.halfUp * signsV[i]),
					c.y + f.normal.y * f.offset + f.right.y * (f.halfRight * signsU[i]) + f.up.y * (f.halfUp * signsV[i]),
					c.z + f.normal.z * f.offset + f.right.z * (f.halfRight * signsU[i]) + f.up.z * (f.halfUp * signsV[i]));
				v.normal = f.normal;
				v.color = DirectX::XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f);
				// Vは上下反転させて、画像の上が箱の上を向くようにする。
				v.texcoord = DirectX::XMFLOAT2(
					(signsU[i] * 0.5f + 0.5f) * uRepeat,
					(1.0f - (signsV[i] * 0.5f + 0.5f)) * vRepeat);
				outVertices.push_back(v);
			}

			// 外から見て時計回り（DX12 の表面）にする。逆向きだと Unlit の裏面カリングで
			// 手前の面が消え、奥の面と、壁に落ちた鎖の形の影（紺色）だけが見えていた。
			outIndices.push_back(base + 0);
			outIndices.push_back(base + 1);
			outIndices.push_back(base + 2);
			outIndices.push_back(base + 0);
			outIndices.push_back(base + 2);
			outIndices.push_back(base + 3);
		}
	}
};
} // namespace ECS

// 旧ソース互換: ホットリロードの登録キーは従来の文字列名を維持する。
using cmp_ChainLock = ECS::cmp_ChainLock;

void Register_cmp_ChainLock(HotReload::HostContext& host, HotReload::SceneContext& scene);
