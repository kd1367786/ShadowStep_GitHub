#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

#include <DirectXMath.h>

#include "Framework/Graphics/Particles/ScreenParticleRenderer.h"

class Texture;

// =====================================================================
// 画面上の粒（Sprite2D パスに描く2Dの粒）の共通部品。
//
// 粒はワールド位置（anchor）に貼り付き、そこから画面の上を2Dで動く。
// 動かし方と描き方は、CPU版（CpuScreenParticleSystem）と GPU版（GpuScreenParticleSystem）で同じ。
//
//  - CPU版: 粒の配列をCPUが持ち、毎フレーム動かして画面へ映し、画像ごとに1回のドローコールで描く。
//           粒を後から読んだり書き換えたりできる。数百〜数千個まで向き。
//  - GPU版: 粒の配列をGPUのバッファが持つ。CPUは新しく出す粒を送るだけで、
//           動かす（Compute Shader）・画面へ映す（Vertex Shader）はGPUが行う。粒が多いほど得。
//           出した後の粒をCPUから読むことはできない。
//
// 使う側（sys_GimmickFx・cmp_CpuParticleEmitter・cmp_GpuParticleEmitter）は
// 粒を Add して、Sprite2D パスで Draw を呼ぶだけでよい。
// =====================================================================

// 1つの粒。単位は「2Dの単位（1 = 基準距離で unitPixels ピクセル）」。
struct ScreenParticle
{
	DirectX::XMFLOAT3 anchor{};
	DirectX::XMFLOAT2 offset{};         // 画面上のずれ（右 / 上が正）
	DirectX::XMFLOAT2 velocity{};
	float gravity = 0.0f;               // 画面の下向きの加速度（負なら浮く）
	float drag = 0.0f;                  // 速度の減衰（/秒）
	float age = 0.0f;
	float life = 1.0f;
	float size0 = 0.5f;
	float size1 = 0.5f;
	float rotation = 0.0f;
	float spin = 0.0f;
	DirectX::XMFLOAT4 color0{ 1, 1, 1, 1 };
	DirectX::XMFLOAT4 color1{ 1, 1, 1, 0 };
	int texture = 0;                    // 使う側の画像の番号（描画パスの選び分けに使う）
	bool flat = false;                  // 地面に広がる輪（縦をつぶした楕円で描く）
	float swayAmplitude = 0.0f;         // 横揺れ（落ち葉）
	float swayFrequency = 0.0f;
	float swayPhase = 0.0f;
	float fadeIn = 0.08f;               // 出てくる時のフェード（寿命に対する割合）
	float delay = 0.0f;                 // 出るまでの待ち（秒）
	bool alignToVelocity = false;       // 動く向きへ回す（流れ星の筋）
	float stretch = 0.0f;               // 速さに応じて伸ばす量
	float flip = 0.0f;                  // 裏返る速さ（rad/秒）
	bool classic = false;               // 使う側の「別の絵柄」印（sys_GimmickFx の歯車の火花）

	// どの描画パスで描くか。texture と classic から作る。
	std::uint32_t DrawKey() const
	{
		return static_cast<std::uint32_t>(texture & 0xff) | (classic ? 0x100u : 0u);
	}
};

// 描画パスごとの見た目の決まり（大きさの基準・距離による拡縮・大きすぎる粒の抑え）。
struct ScreenParticleStyle
{
	float unitPixels = 100.0f;      // 2Dの単位1つが基準距離で何ピクセルか（解像度の拡縮込み）
	float depthScaleMin = 0.30f;
	float depthScaleMax = 1.15f;
	float softLimitPixels = 1.0e9f; // これより大きい粒は薄くする
	float hardLimitPixels = 1.0e9f; // これより大きくしない
};

// 1つの描画パス（1回のドローコール）。配列の順に描かれる（奥 → 手前）。
struct ScreenParticleDrawPass
{
	std::uint32_t key = 0;          // ScreenParticle::DrawKey() と一致する粒を描く
	Texture* texture = nullptr;
	bool additive = false;          // true: 光（加算）、false: 物（通常のアルファ）
	ScreenParticleStyle style{};
};

// 1フレームの描画条件（カメラ・画面・全体の倍率）。
struct ScreenParticleView
{
	DirectX::XMFLOAT4X4 viewProjection{};
	float halfWidth = 640.0f;       // 仮想キャンバスの幅/2（ピクセル）
	float halfHeight = 360.0f;
	float canvasHeight = 720.0f;
	float uiScale = 1.0f;           // 1080p で書いた大きさを今の解像度へ合わせる倍率（高さ/1080）
	float referenceDepth = 12.0f;   // この距離で書いた大きさになる
	float sizeScale = 1.0f;
	float alphaScale = 1.0f;
	float flatSquash = 0.38f;
	float ndcCull = 1.6f;

	// 今のカメラと Sprite2D の仮想キャンバスから作る。カメラが無ければ false。
	bool BuildFromActiveCamera();
};

namespace ScreenParticleMath
{
	// CPU版の1フレーム分の動き（GPU版の CS_Update と同じ式）。
	void Step(ScreenParticle& p, float dt);
	// 粒を画面へ映す（GPU版の VS_Gpu と同じ式）。描かない時は false。
	bool Project(const ScreenParticle& p, const ScreenParticleView& view, const ScreenParticleStyle& style, ScreenParticleInstance& out);
	GpuScreenParticle ToGpu(const ScreenParticle& p);
}

// ---------------------------------------------------------------------
// CPU版
// ---------------------------------------------------------------------
class CpuScreenParticleSystem
{
public:
	explicit CpuScreenParticleSystem(std::size_t capacity = 2000) : m_capacity(capacity) {}

	void SetCapacity(std::size_t capacity);
	std::size_t Capacity() const { return m_capacity; }
	std::size_t Count() const { return m_particles.size(); }

	// 上限を超えたら古い粒から消す。
	void Add(const ScreenParticle& p);
	void Simulate(float dt);
	void Clear() { m_particles.clear(); }

	// passes の順に、画像ごとに1回ずつ描く。最後に SpriteShader の状態へ戻す。
	void Draw(const ScreenParticleView& view, const ScreenParticleDrawPass* passes, std::size_t passCount);

private:
	std::size_t m_capacity = 2000;
	std::deque<ScreenParticle> m_particles;
	std::vector<std::vector<ScreenParticleInstance>> m_buckets; // パスごとの描画データ（使い回す）
	std::unordered_map<std::uint32_t, std::size_t> m_passIndex;
};

// ---------------------------------------------------------------------
// GPU版
// ---------------------------------------------------------------------
class GpuScreenParticleSystem
{
public:
	explicit GpuScreenParticleSystem(std::uint32_t capacity = 4096) : m_capacity(capacity) {}
	~GpuScreenParticleSystem();
	GpuScreenParticleSystem(const GpuScreenParticleSystem&) = delete;
	GpuScreenParticleSystem& operator=(const GpuScreenParticleSystem&) = delete;

	// GPUの経路が使えるか（レンダラーの初期化に成功しているか）。
	static bool IsSupported();

	// 容量を変える。変わったらプールを作り直す（今いる粒は消える）。
	void SetCapacity(std::uint32_t capacity);
	std::uint32_t Capacity() const { return m_capacity; }

	// 新しい粒を送る。実際にGPUへ入るのは次の Draw。
	void Add(const ScreenParticle& p);
	// 時間を進める。実際に動かすのは次の Draw（Compute Shader）。
	void Advance(float dt);
	void Clear();

	// 生きているはずの粒の数（寿命から数えた目安。GPUから読み戻さない）。
	std::size_t ApproxCount() const { return m_expiry.size() + m_pending.size(); }

	// 新しい粒を入れて動かし、passes の順に描く。最後に SpriteShader の状態へ戻す。
	// 1フレームに何回呼んでも、動かすのは最初の1回だけ。
	void Draw(const ScreenParticleView& view, const ScreenParticleDrawPass* passes, std::size_t passCount);

private:
	bool EnsurePool();

	std::uint32_t m_capacity = 4096;
	ScreenParticleRenderer::PoolHandle m_pool = ScreenParticleRenderer::kInvalidPool;
	std::vector<GpuScreenParticle> m_pending;
	float m_pendingDt = 0.0f;
	float m_time = 0.0f;
	bool m_clearRequested = false;
	// 絵柄ごとに「いつまで粒が残るか」。残っていない絵柄はドローコールを出さない。
	std::unordered_map<std::uint32_t, float> m_aliveUntil;
	std::deque<float> m_expiry; // 粒ごとの消える時刻（数の目安用）
};
