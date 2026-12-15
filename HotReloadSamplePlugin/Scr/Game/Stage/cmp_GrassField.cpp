#include "Pch.h"
#include "Scr/Game/Stage/cmp_GrassField.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <cstring>
#include <iterator>
#include <memory>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Framework/Core/JobSystem.h"
#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Physics/PhysicsWorld.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Scene/SceneManager.h"
#include "Scr/Common/Particle/ParticleEmitterCommon.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Scr/Game/Gimmick/cmp_ChainLock.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Gimmick/cmp_TimePhasePlatform.h"
#include "Scr/Game/Gimmick/cmp_TreeGrowth.h"
#include "Scr/Game/Player/cmp_Player.h"

using namespace DirectX;

namespace
{
	// ---- 配置 ----
	constexpr float kCellSize = 0.5f;        // 床を調べる升目（m）。升目ごとに上から下へレイを飛ばす。
	constexpr float kChunkSize = 4.0f;       // 描画の区画（m）。区画ごとに1メッシュ（＝1ドローコール）。
	// 区画は高さでも分ける（段差の上下を別の区画にして、カリングと距離判定を正しくするため）。
	// 風の根元マスクは頂点に入れた「株ごとの根元」で作るので、同じ区画の根元の高さがそろっていなくても
	// 根元は揺れない。以前は区画の一番低い頂点を根元とみなしていたため 0.25m で細かく分けており、
	// 起伏のある地面で区画（＝ドローコール）が数百に増えていた。
	constexpr float kChunkYBand = 1.0f;
	constexpr int kMaxLayersPerCell = 4;     // 重なった床（橋の下の床など）を何枚まで調べるか
	constexpr int kAbsoluteMaxBlades = 60000; // 草むらの数の絶対上限（草むら1つ = 60〜80頂点）

	// ---- 草むらの形（glTF） ----
	// 草むら1つ = glTF のメッシュ1つ。高さ 1.0 に正規化して読み、実行時に縦横へ拡大する。
	// 裏からも見えるよう、読み込んだ片面のインデックスに逆回りを足して両面にする。
	constexpr const wchar_t* kClumpModelPath = L"Asset/Model/MyGame/環境/Grass/GrassClump.gltf";
	constexpr float kTemplateBladeWidth = 0.02f; // モデルの葉の根元の幅（高さ 1.0 のとき）。「幅」はこれに対する倍率になる。
	constexpr float kMaxBendAngle = 1.45f;   // これ以上は倒さない（ほぼ地面に伏せる手前）
	constexpr int kWindMode = 5;             // inc_ShaderHeader.hlsli の草専用の風

	// ---- プレイヤー ----
	constexpr int kMaxDynamicChunks = 16;    // 同時にCPUで曲げる区画の数（踏み跡が残る分、少し多め）
	// 動的メッシュは Upload Buffer を書き換えるだけなので、GPUがまだ読んでいる前フレームの分を
	// 上書きしないよう、フレームごとに別のバッファへ書く（Dx12Device::FrameCount と同じ数）。
	constexpr int kDynamicBufferCount = 4;
	constexpr float kTeleportDistance = 3.0f;
	constexpr float kTrailSeconds = 2.0f;    // 踏み跡が消えていく時間の目安（「起き上がる速さ」で割る）
	constexpr float kSettledMotion = 0.006f;

	// ---- 遠くの間引き（連続LOD） ----
	// 区画の中の草むらはランダムな順に並べてあり、i 番目の草むらのランクは (i + 0.5) / 数。
	// 頂点シェーダーが距離に応じて「ランク < 残す割合」の草むらだけを残し（境目はなめらかに縮める）、
	// 残した草むらを太らせる（inc_ShaderHeader.hlsli の ApplyGrassClumpLod）。
	// CPU 側は、区画のいちばん近い点で必要な割合を満たす最小の「先頭から N 個」を描くだけ。
	// 頂点バッファは1本を共有し、インデックスの先頭だけを描くビューを段階ごとに持つ（メモリが増えない）。
	// 以前は段階ごとに別のメッシュ（頂点も別）を作り、13m / 28m で「ポン」と切り替えていたため、
	// 切り替わる瞬間の形の変化が FSR3 の履歴に残って残像・ちらつきになっていた。
	constexpr int kLodLevels = 4;              // 先頭から 1, 1/2, 1/4, 1/8
	// 自動の時の「全部描く距離」: 20m の所で画面上の密度が約 10 株/㎡ になるように決める。
	constexpr float kLodAutoRefDistance = 20.0f;
	constexpr float kLodAutoRefDensity = 10.0f;
	constexpr float kLodMaxWiden = 2.5f;       // 間引いた分、草むらを太らせる倍率の上限

	// ---- 描画のまとめ ----
	// 区画（4m）ごとに1回ずつ描くと、草だけで描画が二百数十回になり、GBuffer と Velocity の両方で
	// 1回あたりの固定コストが積み重なって GPU 時間の大半を占めていた（頂点・画素の量はほとんど効いていなかった）。
	// そこで XZ が kGroupSize 四方に入る区画を1本の頂点/インデックスバッファにまとめ、まとめ単位で1回だけ描く。
	// インデックスは2つの並びを持つ：
	//   前半 = まとめ全体の草むらをランク順に並べたもの（先頭から N 個 = 遠くの間引きの段。まとめて描く用）
	//   後半 = 区画ごとの並び（区画の LOD の段はその先頭から N 個。プレイヤーに押されている区画がある時、
	//          その区画だけ動的メッシュに差し替え、残りの区画を個別に描く用）
	// 頂点は共有するので、増えるのはインデックス（4byte/個）だけ。
	constexpr float kGroupSize = 16.0f;
	// カメラから（水平に）この距離より近い草は、根元へ縮めて描く（視界をふさがず、重なり描きも減る）。
	constexpr float kCameraFadeRadius = 1.8f;

	// ---- 配置のキャッシュ ----
	// 床を調べた結果をファイルに残し、次からはステージ読み込みの最初のフレームで草を出す。
	// キーは設定・位置と、静的なコライダーの配置から作るので、ステージを作り変えれば自動で調べ直す。
	constexpr const char* kCacheDir = "AssetCache/GrassCache";
	constexpr uint32_t kCacheMagic = 0x31535247u; // "GRS1"
	// 4: 葉1本 → glTF の草むら1つ（Blade に variant を追加）
	// 5: 区画の高さの分け方を 1m にし、区画内の草むらをランダムな順（LOD のランク順）に並べた
	constexpr uint32_t kCacheVersion = 5;

	// ---- 再構築 ----
	constexpr float kRebuildDebounceSeconds = 0.35f;
	constexpr int kStartDelayFrames = 3;     // 物理のコライダーが作られるのを少し待ってから調べる
	// ステージは非同期で読み込まれ、床のコライダーは少しずつ物理へ登録される。
	// 全部そろい、しばらく数が変わらなくなってから調べる（以前は早すぎて、床がほぼ無い状態を調べていた）。
	constexpr int kPhysicsStableFrames = 8;
	// 初回起動（キャッシュ無し）は地形の静的コライダーを別スレッドで作るため十数秒かかることがある。
	// 待ち切れずに床が足りないまま調べると、後でコライダーが増えた時に作り直して草が生え直すので、長めに待つ。
	// この待ちはロード画面の裏（SceneManager::HoldCurrentScenePresentation）で行う。
	constexpr float kPhysicsWaitTimeoutSeconds = 30.0f;
	constexpr int kMaxEmptyRetries = 6;
	constexpr float kEmptyRetrySeconds = 1.5f;

	// 草を作っている途中なら、この時刻まで「ロード中」とみなす（毎フレーム延ばす）。
	// 草のSystemが動かなくなった（草の無いシーンへ移った）ら、すぐ期限が切れて false になる。
	std::chrono::steady_clock::time_point g_grassLoadingUntil{};
	constexpr auto kGrassLoadingHold = std::chrono::milliseconds(300);

	float Finite(float v, float fallback) { return std::isfinite(v) ? v : fallback; }
	float Saturate(float v) { return std::clamp(v, 0.0f, 1.0f); }
	float SmoothStep01(float t) { t = Saturate(t); return t * t * (3.0f - 2.0f * t); }

	uint32_t Hash32(uint32_t x)
	{
		x ^= x >> 16; x *= 0x7feb352dU;
		x ^= x >> 15; x *= 0x846ca68bU;
		x ^= x >> 16;
		return x;
	}

	uint32_t HashCell(int x, int z, int layer, int seed)
	{
		uint32_t h = Hash32(static_cast<uint32_t>(x) * 73856093U);
		h = Hash32(h ^ (static_cast<uint32_t>(z) * 19349663U));
		h = Hash32(h ^ (static_cast<uint32_t>(layer) * 83492791U));
		return Hash32(h ^ static_cast<uint32_t>(seed) * 2654435761U);
	}

	float Hash01(int x, int z, int seed)
	{
		return static_cast<float>(HashCell(x, z, 7, seed) & 0xFFFFFFu) / 16777215.0f;
	}

	// 草むらのまだら（低い所・濃い所）を作る値ノイズ。
	float ValueNoise(float x, float z, int seed)
	{
		const float fx = std::floor(x), fz = std::floor(z);
		const int ix = static_cast<int>(fx), iz = static_cast<int>(fz);
		const float tx = SmoothStep01(x - fx), tz = SmoothStep01(z - fz);
		const float a = Hash01(ix, iz, seed), b = Hash01(ix + 1, iz, seed);
		const float c = Hash01(ix, iz + 1, seed), d = Hash01(ix + 1, iz + 1, seed);
		return (a + (b - a) * tx) + ((c + (d - c) * tx) - (a + (b - a) * tx)) * tz;
	}

	XMFLOAT3 Lerp3(const XMFLOAT3& a, const XMFLOAT3& b, float t)
	{
		return XMFLOAT3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
	}

	uint64_t FnvMix(uint64_t h, const void* data, size_t size)
	{
		const auto* p = static_cast<const unsigned char*>(data);
		for (size_t i = 0; i < size; ++i) { h ^= p[i]; h *= 1099511628211ull; }
		return h;
	}

	template<class T>
	uint64_t FnvValue(uint64_t h, const T& v) { return FnvMix(h, &v, sizeof(T)); }

	// 床に立てる草むら1つ（キャッシュへそのまま書くので、ポインタ等は持たない）。
	struct Blade
	{
		XMFLOAT3 root{};
		float height = 0.7f;               // 草むらの高さ（m）
		float width = 1.0f;                // 横の倍率（モデルに対して）
		float sideX = 1.0f, sideZ = 0.0f;  // 草むらの向き（Y軸まわりの回転の cos / sin）
		float leanX = 0.0f, leanZ = 0.0f;  // 自然な傾き（向き × 角度）
		XMFLOAT3 tint{ 1.0f, 1.0f, 1.0f };
		uint32_t variant = 0;              // どの草むらモデルを使うか
	};

	// ---------------------------------------------------------------
	// 草むらのモデル（glTF）
	// ---------------------------------------------------------------
	struct ClumpVertex
	{
		XMFLOAT3 pos{};     // 根元が原点、高さ 1.0 に正規化
		XMFLOAT3 normal{ 0.0f, 1.0f, 0.0f };
		XMFLOAT2 uv{};
		XMFLOAT4 color{ 1.0f, 1.0f, 1.0f, 1.0f };
		float grad = 0.0f;  // 根元→先の色の混ぜ具合（読み込み時に計算しておく）
	};

	struct ClumpTemplate
	{
		std::vector<ClumpVertex> verts;
		std::vector<uint32_t> indices;     // 両面分（表 + 逆回りの裏）
	};

	struct ClumpLibrary
	{
		bool loaded = false;
		bool fromFile = false;
		std::vector<ClumpTemplate> templates;
	};

	ClumpLibrary g_clumps;

	// glTF の accessor を float 配列で読む（float / 正規化整数 / インデックス用の整数に対応）。
	bool ReadGltfAccessor(const Json& gltf, const std::vector<uint8_t>& bin, int accessorIndex, int wantComponents,
		std::vector<float>& out, size_t& count)
	{
		out.clear(); count = 0;
		if (!gltf.contains("accessors") || accessorIndex < 0 || accessorIndex >= static_cast<int>(gltf["accessors"].size())) return false;
		const Json& acc = gltf["accessors"][accessorIndex];
		if (!acc.contains("bufferView")) return false;
		const int viewIndex = acc.value("bufferView", -1);
		if (!gltf.contains("bufferViews") || viewIndex < 0 || viewIndex >= static_cast<int>(gltf["bufferViews"].size())) return false;
		const Json& view = gltf["bufferViews"][viewIndex];
		if (view.value("buffer", 0) != 0) return false;

		const std::string type = acc.value("type", std::string("SCALAR"));
		int comps = 1;
		if (type == "VEC2") comps = 2; else if (type == "VEC3") comps = 3; else if (type == "VEC4") comps = 4;
		if (comps < wantComponents && !(wantComponents == 4 && comps == 3)) return false;
		const int ctype = acc.value("componentType", 5126);
		size_t csize = 4;
		if (ctype == 5121 || ctype == 5120) csize = 1; else if (ctype == 5123 || ctype == 5122) csize = 2;
		const bool normalized = acc.value("normalized", false);
		count = acc.value("count", static_cast<size_t>(0));
		const size_t offset = view.value("byteOffset", static_cast<size_t>(0)) + acc.value("byteOffset", static_cast<size_t>(0));
		const size_t stride = view.value("byteStride", static_cast<size_t>(0)) ? view.value("byteStride", static_cast<size_t>(0)) : csize * comps;
		if (count == 0 || offset + stride * (count - 1) + csize * comps > bin.size()) return false;

		out.resize(count * wantComponents, 1.0f);
		for (size_t i = 0; i < count; ++i)
		{
			const uint8_t* p = bin.data() + offset + stride * i;
			for (int c = 0; c < (std::min)(comps, wantComponents); ++c)
			{
				float v = 0.0f;
				const uint8_t* q = p + csize * c;
				switch (ctype)
				{
				case 5126: { float f; std::memcpy(&f, q, 4); v = f; break; }
				case 5125: { uint32_t u; std::memcpy(&u, q, 4); v = static_cast<float>(u); break; }
				case 5123: { uint16_t u; std::memcpy(&u, q, 2); v = normalized ? u / 65535.0f : static_cast<float>(u); break; }
				case 5121: { v = normalized ? *q / 255.0f : static_cast<float>(*q); break; }
				case 5122: { int16_t s; std::memcpy(&s, q, 2); v = normalized ? (std::max)(s / 32767.0f, -1.0f) : static_cast<float>(s); break; }
				case 5120: { const int8_t s = static_cast<int8_t>(*q); v = normalized ? (std::max)(s / 127.0f, -1.0f) : static_cast<float>(s); break; }
				default: return false;
				}
				out[i * wantComponents + c] = v;
			}
		}
		return true;
	}

	bool LoadClumpGltf(const std::filesystem::path& path, std::vector<ClumpTemplate>& out)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in) return false;
		Json gltf = Json::parse(in, nullptr, false);
		if (gltf.is_discarded() || !gltf.contains("meshes") || !gltf.contains("buffers") || gltf["buffers"].empty()) return false;
		const std::string uri = gltf["buffers"][0].value("uri", std::string());
		if (uri.empty() || uri.rfind("data:", 0) == 0) return false; // 埋め込みは扱わない（.bin を横に置く形式だけ）
		std::ifstream binIn(path.parent_path() / std::filesystem::path(std::u8string(uri.begin(), uri.end())), std::ios::binary);
		if (!binIn) return false;
		std::vector<uint8_t> bin((std::istreambuf_iterator<char>(binIn)), std::istreambuf_iterator<char>());

		for (const Json& mesh : gltf["meshes"])
		{
			if (!mesh.contains("primitives")) continue;
			ClumpTemplate t;
			for (const Json& prim : mesh["primitives"])
			{
				if (prim.value("mode", 4) != 4 || !prim.contains("attributes") || !prim.contains("indices")) continue;
				const Json& attr = prim["attributes"];
				if (!attr.contains("POSITION")) continue;
				std::vector<float> pos, nrm, uv, col, idx;
				size_t n = 0, nn = 0, nu = 0, nc = 0, ni = 0;
				if (!ReadGltfAccessor(gltf, bin, attr["POSITION"].get<int>(), 3, pos, n)) continue;
				if (!ReadGltfAccessor(gltf, bin, prim["indices"].get<int>(), 1, idx, ni) || ni < 3) continue;
				const bool hasN = attr.contains("NORMAL") && ReadGltfAccessor(gltf, bin, attr["NORMAL"].get<int>(), 3, nrm, nn) && nn == n;
				const bool hasU = attr.contains("TEXCOORD_0") && ReadGltfAccessor(gltf, bin, attr["TEXCOORD_0"].get<int>(), 2, uv, nu) && nu == n;
				const bool hasC = attr.contains("COLOR_0") && ReadGltfAccessor(gltf, bin, attr["COLOR_0"].get<int>(), 4, col, nc) && nc == n;

				const uint32_t base = static_cast<uint32_t>(t.verts.size());
				for (size_t i = 0; i < n; ++i)
				{
					ClumpVertex v;
					v.pos = XMFLOAT3(pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]);
					if (hasN) v.normal = XMFLOAT3(nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]);
					if (hasU) v.uv = XMFLOAT2(uv[i * 2], uv[i * 2 + 1]);
					if (hasC) v.color = XMFLOAT4(col[i * 4], col[i * 4 + 1], col[i * 4 + 2], 1.0f);
					t.verts.push_back(v);
				}
				for (size_t i = 0; i + 2 < ni; i += 3)
				{
					const uint32_t a = static_cast<uint32_t>(idx[i]), b = static_cast<uint32_t>(idx[i + 1]), c = static_cast<uint32_t>(idx[i + 2]);
					if (a >= n || b >= n || c >= n) continue;
					t.indices.insert(t.indices.end(), { base + a, base + b, base + c });
				}
			}
			if (t.verts.empty() || t.indices.empty()) continue;

			// 根元を y=0、一番高い所を 1.0 にそろえる（どんな大きさで作ったモデルでも同じ設定で使えるように）。
			float minY = t.verts[0].pos.y, maxY = minY;
			for (const auto& v : t.verts) { minY = (std::min)(minY, v.pos.y); maxY = (std::max)(maxY, v.pos.y); }
			const float inv = 1.0f / (std::max)(maxY - minY, 1.0e-4f);
			for (auto& v : t.verts) { v.pos.x *= inv; v.pos.y = (v.pos.y - minY) * inv; v.pos.z *= inv; }

			// 裏面の三角形は持たない。草は Early-Z 指定（SetEarlyDepthOpaqueHint）で描き、その PSO がカリングなしで両面を描く
			// （以前は逆回りの三角形を複製していたので、三角形も頂点シェーダーの仕事も倍だった）。
			out.push_back(std::move(t));
		}
		return !out.empty();
	}

	// モデルが読めなかった時の代わり：直立した葉を数本束ねた草むらをその場で作る。
	ClumpTemplate MakeFallbackClump()
	{
		ClumpTemplate t;
		constexpr int kBlades = 6;
		constexpr float kRowT[4] = { 0.0f, 0.34f, 0.60f, 0.82f };
		constexpr float kRowW[4] = { 1.0f, 0.90f, 0.70f, 0.40f };
		for (int j = 0; j < kBlades; ++j)
		{
			const float ang = j * 2.39996f;
			const float r = j == 0 ? 0.0f : 0.02f + 0.04f * (j / static_cast<float>(kBlades));
			const float rx = std::cos(ang) * r, rz = std::sin(ang) * r;
			const float h = j == 0 ? 1.0f : 0.65f + 0.3f * std::fmod(j * 0.618f, 1.0f);
			const float sx = -std::sin(ang), sz = std::cos(ang);
			const float lean = 0.06f + 0.05f * (r / 0.06f);
			const uint32_t base = static_cast<uint32_t>(t.verts.size());
			for (int row = 0; row < 4; ++row)
			{
				const float y = kRowT[row] * h;
				const float off = std::sin(lean) * y + 0.08f * y * y;
				const float half = kTemplateBladeWidth * 0.5f * kRowW[row];
				for (int side = 0; side < 2; ++side)
				{
					const float s = side ? 1.0f : -1.0f;
					ClumpVertex v;
					v.pos = XMFLOAT3(rx + std::cos(ang) * off + sx * half * s, y, rz + std::sin(ang) * off + sz * half * s);
					v.uv = XMFLOAT2(side ? 1.0f : 0.0f, 1.0f - kRowT[row]);
					t.verts.push_back(v);
				}
			}
			ClumpVertex tip;
			const float off = std::sin(lean) * h + 0.08f * h * h;
			tip.pos = XMFLOAT3(rx + std::cos(ang) * off, h, rz + std::sin(ang) * off);
			tip.uv = XMFLOAT2(0.5f, 0.0f);
			t.verts.push_back(tip);
			const uint32_t tris[7][3] = { {0,2,1},{1,2,3},{2,4,3},{3,4,5},{4,6,5},{5,6,7},{6,8,7} };
			for (const auto& tr : tris) t.indices.insert(t.indices.end(), { base + tr[0], base + tr[1], base + tr[2] });
		}
		// 裏面は持たない（カリングなしの PSO で両面を描く。LoadClumpGltf と同じ）。
		return t;
	}

	const ClumpLibrary& Clumps()
	{
		if (g_clumps.loaded) return g_clumps;
		g_clumps.loaded = true;
		g_clumps.templates.clear();
		try
		{
			g_clumps.fromFile = LoadClumpGltf(std::filesystem::path(kClumpModelPath), g_clumps.templates);
		}
		catch (...)
		{
			g_clumps.templates.clear();
			g_clumps.fromFile = false;
		}
		if (!g_clumps.fromFile)
		{
			g_clumps.templates.clear();
			g_clumps.templates.push_back(MakeFallbackClump());
			for (auto& v : g_clumps.templates.back().verts) v.grad = std::pow(std::clamp(v.pos.y, 0.0f, 1.0f), 0.7f);
			Debug::Logger::Instance().Warn("Grass", "cmp_GrassField: GrassClump.gltf を読めなかったので、組み込みの草むらを使います");
		}
		else
		{
			for (auto& t : g_clumps.templates)
				for (auto& v : t.verts) v.grad = std::pow(std::clamp(v.pos.y, 0.0f, 1.0f), 0.7f);
			Debug::Logger::Instance().Info("Grass", "cmp_GrassField: GrassClump.gltf から草むら %d 種類を読み込みました",
				static_cast<int>(g_clumps.templates.size()));
		}
		return g_clumps;
	}

	const ClumpTemplate& TemplateOf(const Blade& b)
	{
		const auto& lib = Clumps();
		return lib.templates[b.variant % lib.templates.size()];
	}

	// 草むら1つぶんの頂点を作る。bend はプレイヤーに押された分の曲がり（向き × 角度）。
	// 草むらは根元から先まで同じ曲率で曲がる弧として倒すので、倒れても葉の長さが変わらない。
	// rank は遠くの間引き（連続LOD）の順番（0..1）。
	// 草はスキンを使わないので、boneWeight に (ランク, 根元XYZ) を入れて頂点シェーダーへ渡す。
	// boneIndex は「前のフレームの位置との差」用（プレイヤーに押された分。ここでは 0 にしておく）。
	void BuildClumpVertices(const Blade& b, const ClumpTemplate& tpl, float baseY, const XMFLOAT2& bend, float rank,
		const XMFLOAT3& rootColor, const XMFLOAT3& tipColor, SimpleVertex* out)
	{
		float bx = b.leanX + bend.x;
		float bz = b.leanZ + bend.y;
		float theta = std::sqrt(bx * bx + bz * bz);
		float dirX = 1.0f, dirZ = 0.0f;
		if (theta > 1.0e-5f) { dirX = bx / theta; dirZ = bz / theta; }
		theta = (std::min)(theta, kMaxBendAngle);
		const bool straight = theta < 1.0e-4f;
		const float invTheta = straight ? 0.0f : 1.0f / theta;

		const float h = b.height;
		const float ws = b.width;
		const float rootLocalY = b.root.y - baseY;
		const XMFLOAT4 clumpInfo(rank, b.root.x, rootLocalY, b.root.z);
		const float c = b.sideX, s = b.sideZ;

		for (size_t i = 0; i < tpl.verts.size(); ++i)
		{
			const ClumpVertex& tv = tpl.verts[i];
			const float t = std::clamp(tv.pos.y, 0.0f, 1.0f);
			// 草むら内の横の位置（向きを回して幅の倍率を掛ける）。
			const float ox = (tv.pos.x * c - tv.pos.z * s) * ws;
			const float oz = (tv.pos.x * s + tv.pos.z * c) * ws;

			// 背骨（弧）。高さ t の所の横ずれと高さ。
			float horiz, vert, sinA = 0.0f, cosA = 1.0f;
			if (straight) { horiz = 0.0f; vert = h * t; }
			else
			{
				const float a = theta * t;
				sinA = std::sin(a); cosA = std::cos(a);
				horiz = h * (1.0f - cosA) * invTheta;
				vert = h * sinA * invTheta;
			}

			SimpleVertex& v = out[i];
			v = SimpleVertex{};
			v.position = XMFLOAT3(b.root.x + ox + dirX * horiz, rootLocalY + vert, b.root.z + oz + dirZ * horiz);

			// 法線：モデルの法線を回し、倒れた分だけ傾ける。そのままだと横から光を受けて裏表で明暗が割れるので、
			// 上向きへ大きく寄せる（草でよく使う手）。両面とも同じ法線で、地面となじむ明るさになる。
			float nx = tv.normal.x * c - tv.normal.z * s;
			float nz = tv.normal.x * s + tv.normal.z * c;
			float ny = tv.normal.y;
			if (!straight)
			{
				// 倒れる向き（dir）と上の面で回す。
				const float along = nx * dirX + nz * dirZ;
				const float newAlong = along * cosA - ny * sinA;
				const float newY = along * sinA + ny * cosA;
				nx += dirX * (newAlong - along);
				nz += dirZ * (newAlong - along);
				ny = newY;
			}
			if (ny < 0.0f) { nx = -nx; ny = -ny; nz = -nz; }
			XMFLOAT3 m(nx * 0.35f, 0.82f + ny * 0.35f, nz * 0.35f);
			if (!straight) { m.x += dirX * sinA * 0.5f; m.z += dirZ * sinA * 0.5f; }
			const float len = std::sqrt(m.x * m.x + m.y * m.y + m.z * m.z);
			v.normal = len > 1.0e-6f ? XMFLOAT3(m.x / len, m.y / len, m.z / len) : XMFLOAT3(0.0f, 1.0f, 0.0f);

			// 色：根元は暗く（草むらの奥の影）、先ほど明るい。葉ごとの色むら（モデルの頂点色）と草むらの色合いを掛ける。
			const XMFLOAT3 g = Lerp3(rootColor, tipColor, tv.grad);
			v.color = XMFLOAT4(g.x * b.tint.x * tv.color.x, g.y * b.tint.y * tv.color.y, g.z * b.tint.z * tv.color.z, 1.0f);
			v.texcoord = tv.uv;
			v.tangent = XMFLOAT4(c, 0.0f, s, 1.0f);
			v.boneIndex = XMUINT4(0, 0, 0, 0);
			v.boneWeight = clumpInfo;
		}
	}

	// 頂点の boneIndex.xyz に「前のフレームの位置 - 今の位置」を float のビット列で入れる（Velocity パス用）。
	void SetPrevFrameOffset(SimpleVertex& v, float dx, float dy, float dz)
	{
		v.boneIndex.x = std::bit_cast<uint32_t>(dx);
		v.boneIndex.y = std::bit_cast<uint32_t>(dy);
		v.boneIndex.z = std::bit_cast<uint32_t>(dz);
		v.boneIndex.w = 0;
	}

	void AppendClumpIndices(std::vector<uint32_t>& idx, const ClumpTemplate& tpl, uint32_t base)
	{
		for (uint32_t i : tpl.indices) idx.push_back(base + i);
	}

	SimpleVertex MakeBoundsVertex(const XMFLOAT3& p)
	{
		SimpleVertex v{};
		v.position = p;
		v.normal = XMFLOAT3(0.0f, 1.0f, 0.0f);
		v.color = XMFLOAT4(0.0f, 0.0f, 0.0f, 1.0f);
		v.texcoord = XMFLOAT2(0.0f, 0.0f);
		v.tangent = XMFLOAT4(1.0f, 0.0f, 0.0f, 1.0f);
		v.boneIndex = XMUINT4(0, 0, 0, 0);
		v.boneWeight = XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f);
		return v;
	}

	void DeferReleasePolygon(std::shared_ptr<Polygon3D>& poly)
	{
		if (poly) ParticleEmitterRuntime::DeferRelease(std::shared_ptr<void>(poly));
		poly.reset();
	}
}

// =====================================================================
// コンポーネント
// =====================================================================
void ECS::cmp_GrassField::SaveData(Json& json) const
{
	json["version"] = 2;
	json["enabled"] = enabled;
	json["areaHalfX"] = areaHalfX;
	json["areaHalfZ"] = areaHalfZ;
	json["scanUp"] = scanUp;
	json["scanDown"] = scanDown;
	json["density"] = density;
	json["maxBlades"] = maxBlades;
	json["minGroundNormalY"] = minGroundNormalY;
	json["groundOnlyType"] = groundOnlyType;
	json["mainSurfaceOnly"] = mainSurfaceOnly;
	json["seed"] = seed;
	json["bladeHeight"] = bladeHeight;
	json["bladeHeightJitter"] = bladeHeightJitter;
	json["bladeWidth"] = bladeWidth;
	json["bladeLean"] = bladeLean;
	json["rootColor"] = { rootColor.x, rootColor.y, rootColor.z };
	json["tipColor"] = { tipColor.x, tipColor.y, tipColor.z };
	json["colorJitter"] = colorJitter;
	json["castShadow"] = castShadow;
	json["drawDistance"] = drawDistance;
	json["lodDistance"] = lodDistance;
	json["lodFarKeep"] = lodMinKeep;
	json["windStrength"] = windStrength;
	json["windSpeed"] = windSpeed;
	json["windWaveScale"] = windWaveScale;
	json["windGust"] = windGust;
	json["windDirectionDeg"] = windDirectionDeg;
	json["reactToGlobalWind"] = reactToGlobalWind;
	json["timeReact"] = timeReact;
	json["playerInteraction"] = playerInteraction;
	json["interactionRadius"] = interactionRadius;
	json["pushStrength"] = pushStrength;
	json["dragStrength"] = dragStrength;
	json["recoverSpeed"] = recoverSpeed;
}

void ECS::cmp_GrassField::LoadData(const Json& json)
{
	auto readF = [&](const char* key, float current, float fallback, float lo, float hi)
	{
		if (!json.contains(key) || !json[key].is_number()) return current;
		return std::clamp(Finite(json[key].get<float>(), fallback), lo, hi);
	};
	auto readColor = [&](const char* key, XMFLOAT3& c)
	{
		if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
		const auto& a = json[key];
		if (!a[0].is_number() || !a[1].is_number() || !a[2].is_number()) return;
		c = XMFLOAT3(
			std::clamp(Finite(a[0].get<float>(), c.x), 0.0f, 4.0f),
			std::clamp(Finite(a[1].get<float>(), c.y), 0.0f, 4.0f),
			std::clamp(Finite(a[2].get<float>(), c.z), 0.0f, 4.0f));
	};

	// version 1 は葉1本ずつの短い草だった。見た目・密度・風の値はそのまま使うと草むらに合わないので、
	// 新しい既定値（長く直立した、生い茂った草）のままにする。範囲・向き・ON/OFF などは引き継ぐ。
	const int version = (json.contains("version") && json["version"].is_number_integer()) ? json["version"].get<int>() : 1;
	const bool legacy = version < 2;

	enabled = json.value("enabled", enabled);
	areaHalfX = readF("areaHalfX", areaHalfX, 40.0f, 0.5f, 500.0f);
	areaHalfZ = readF("areaHalfZ", areaHalfZ, 40.0f, 0.5f, 500.0f);
	scanUp = readF("scanUp", scanUp, 40.0f, 0.0f, 500.0f);
	scanDown = readF("scanDown", scanDown, 40.0f, 0.0f, 500.0f);
	if (!legacy)
	{
		density = readF("density", density, 9.0f, 0.0f, 60.0f);
		if (json.contains("maxBlades") && json["maxBlades"].is_number_integer())
			maxBlades = std::clamp(json["maxBlades"].get<int>(), 0, kAbsoluteMaxBlades);
	}
	minGroundNormalY = readF("minGroundNormalY", minGroundNormalY, 0.82f, 0.0f, 1.0f);
	groundOnlyType = json.value("groundOnlyType", groundOnlyType);
	mainSurfaceOnly = json.value("mainSurfaceOnly", mainSurfaceOnly);
	if (json.contains("seed") && json["seed"].is_number_integer()) seed = json["seed"].get<int>();
	if (!legacy)
	{
		bladeHeight = readF("bladeHeight", bladeHeight, 0.75f, 0.02f, 3.0f);
		bladeHeightJitter = readF("bladeHeightJitter", bladeHeightJitter, 0.35f, 0.0f, 0.95f);
		bladeWidth = readF("bladeWidth", bladeWidth, 0.022f, 0.002f, 0.2f);
		bladeLean = readF("bladeLean", bladeLean, 0.05f, 0.0f, 1.2f);
		readColor("rootColor", rootColor);
		readColor("tipColor", tipColor);
		colorJitter = readF("colorJitter", colorJitter, 0.16f, 0.0f, 1.0f);
	}
	castShadow = json.value("castShadow", castShadow);
	if (!legacy) drawDistance = readF("drawDistance", drawDistance, 60.0f, 1.0f, 1000.0f);
	lodDistance = readF("lodDistance", lodDistance, 0.0f, 0.0f, 500.0f);
	lodMinKeep = readF("lodFarKeep", lodMinKeep, 1.0f, 0.02f, 1.0f);
	if (!legacy)
	{
		windStrength = readF("windStrength", windStrength, 1.0f, 0.0f, 10.0f);
		windSpeed = readF("windSpeed", windSpeed, 1.8f, 0.0f, 30.0f);
		windWaveScale = readF("windWaveScale", windWaveScale, 0.45f, 0.01f, 20.0f);
		windGust = readF("windGust", windGust, 1.0f, 0.0f, 4.0f);
	}
	windDirectionDeg = readF("windDirectionDeg", windDirectionDeg, 35.0f, -360.0f, 360.0f);
	reactToGlobalWind = json.value("reactToGlobalWind", reactToGlobalWind);
	timeReact = json.value("timeReact", timeReact);
	playerInteraction = json.value("playerInteraction", playerInteraction);
	if (!legacy) interactionRadius = readF("interactionRadius", interactionRadius, 0.9f, 0.05f, 10.0f);
	pushStrength = readF("pushStrength", pushStrength, 1.0f, 0.0f, 5.0f);
	dragStrength = readF("dragStrength", dragStrength, 1.0f, 0.0f, 5.0f);
	recoverSpeed = readF("recoverSpeed", recoverSpeed, 1.0f, 0.1f, 5.0f);
	requestRebuild = true;
}

void ECS::cmp_GrassField::ExposeToEditor()
{
	ImGui::TextWrapped("ステージの床に長い草むらを生やします。突風の帯でなびき、プレイヤーが通ると押しのけられて倒れ、ゆっくり起き上がります。");
	ImGui::TextDisabled("草むらの形: Asset/Model/MyGame/環境/Grass/GrassClump.gltf");
	ImGui::TextDisabled("このオブジェクトの位置を中心にした範囲の床（上向きの面）を物理のレイで調べて生やします。");
	ImGui::Checkbox("有効###Enabled", &enabled);

	if (ImGui::CollapsingHeader("生やす範囲###GrassArea", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::DragFloat("横の半分 X###AreaX", &areaHalfX, 0.1f, 0.5f, 500.0f, "%.1f m");
		ImGui::DragFloat("横の半分 Z###AreaZ", &areaHalfZ, 0.1f, 0.5f, 500.0f, "%.1f m");
		ImGui::DragFloat("上へ調べる###ScanUp", &scanUp, 0.1f, 0.0f, 500.0f, "%.1f m");
		ImGui::DragFloat("下へ調べる###ScanDown", &scanDown, 0.1f, 0.0f, 500.0f, "%.1f m");
		ImGui::DragFloat("密度###Density", &density, 0.05f, 0.0f, 60.0f, "%.1f 株/㎡");
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("1㎡あたりの草むらの数。草むら1つに葉が6〜9本あります");
		ImGui::DragInt("草むらの上限###MaxBlades", &maxBlades, 100.0f, 0, kAbsoluteMaxBlades);
		ImGui::SliderFloat("床とみなす傾き###MinNormal", &minGroundNormalY, 0.0f, 1.0f, "法線Y >= %.2f");
		ImGui::Checkbox("Ground タイプの床だけ###GroundOnly", &groundOnlyType);
		ImGui::Checkbox("土台（一番広い床）だけ###MainSurfaceOnly", &mainSurfaceOnly);
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("壁・柱・飾りの上面には生やさず、ステージの地面にだけ生やします");
		ImGui::DragInt("乱数の種###Seed", &seed, 1.0f);
	}
	if (ImGui::CollapsingHeader("見た目###GrassLook", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::DragFloat("高さ###BladeHeight", &bladeHeight, 0.005f, 0.02f, 3.0f, "%.3f m");
		ImGui::SliderFloat("高さのばらつき###HeightJitter", &bladeHeightJitter, 0.0f, 0.95f);
		ImGui::DragFloat("葉の幅###BladeWidth", &bladeWidth, 0.0005f, 0.002f, 0.2f, "%.3f m");
		ImGui::SliderFloat("傾き###BladeLean", &bladeLean, 0.0f, 1.2f, "%.2f rad");
		ImGui::ColorEdit3("根元の色###RootColor", &rootColor.x);
		ImGui::ColorEdit3("先の色###TipColor", &tipColor.x);
		ImGui::SliderFloat("色のばらつき###ColorJitter", &colorJitter, 0.0f, 1.0f);
		ImGui::Checkbox("影を落とす###CastShadow", &castShadow);
		ImGui::DragFloat("描く距離###DrawDistance", &drawDistance, 0.5f, 1.0f, 1000.0f, "%.0f m");
		ImGui::DragFloat("全部描く距離###LodDistance", &lodDistance, 0.1f, 0.0f, 500.0f, lodDistance <= 0.0f ? "自動" : "%.1f m");
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("これより遠くの草むらは、画面上の密度が一定になるよう間引いて太らせます（なめらかに切り替わります）。0 = 密度から自動");
		ImGui::SliderFloat("遠くで残す割合###LodMinKeep", &lodMinKeep, 0.02f, 1.0f, lodMinKeep >= 1.0f ? "1 (間引かない)" : "%.3f");
	}
	if (ImGui::CollapsingHeader("風###GrassWind", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::DragFloat("強さ###WindStrength", &windStrength, 0.01f, 0.0f, 10.0f, "x%.2f");
		ImGui::DragFloat("速さ###WindSpeed", &windSpeed, 0.01f, 0.0f, 30.0f, "%.2f");
		ImGui::DragFloat("波の細かさ###WindWave", &windWaveScale, 0.005f, 0.01f, 20.0f, "%.3f");
		ImGui::DragFloat("突風の帯###WindGust", &windGust, 0.01f, 0.0f, 4.0f, "x%.2f");
		if (ImGui::IsItemHovered()) ImGui::SetTooltip("風下へ流れていく強い風の帯。来た所だけ草が大きくなびきます");
		ImGui::DragFloat("向き###WindDir", &windDirectionDeg, 0.5f, -360.0f, 360.0f, "%.0f 度");
		ImGui::Checkbox("全体の風（突風）に反応###GlobalWind", &reactToGlobalWind);
		ImGui::SameLine();
		ImGui::Checkbox("時間操作に反応###TimeReact", &timeReact);
	}
	if (ImGui::CollapsingHeader("プレイヤー###GrassPlayer", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("プレイヤーで揺れる###PlayerInteraction", &playerInteraction);
		ImGui::DragFloat("押しのける範囲###InteractRadius", &interactionRadius, 0.01f, 0.05f, 10.0f, "%.2f m");
		ImGui::DragFloat("倒れる強さ###PushStrength", &pushStrength, 0.01f, 0.0f, 5.0f, "x%.2f");
		ImGui::DragFloat("引きずる強さ###DragStrength", &dragStrength, 0.01f, 0.0f, 5.0f, "x%.2f");
		ImGui::DragFloat("起き上がる速さ###RecoverSpeed", &recoverSpeed, 0.01f, 0.1f, 5.0f, "x%.2f");
	}

	if (ImGui::Button("生やし直す###RebuildGrass")) requestRebuild = true;
	ImGui::Text("草むら: %d 株 / 区画: %d / 揺れている区画: %d", debugBladeCount, debugChunkCount, debugActiveChunks);
	if (debugScanProgress < 1.0f) ImGui::ProgressBar(debugScanProgress, ImVec2(-1.0f, 0.0f), "床を調べています");
	if (!debugStatus.empty()) ImGui::TextDisabled("%s", debugStatus.c_str());
}

// =====================================================================
// システム
// =====================================================================
namespace ECS
{
	class sys_GrassField final : public ISystem
	{
	public:
		~sys_GrassField() override
		{
			for (auto& [key, rt] : m_runtimes) ReleaseRuntime(rt);
			m_runtimes.clear();
		}

		SystemPhaseMask GetPhaseMask() const override
		{
			return PhaseBit(SystemPhase::PreDraw) | PhaseBit(SystemPhase::Draw);
		}

		DrawPhase3D CollectActiveDrawPhases(World& world) override
		{
			DrawPhase3D phases = DrawPhase3D::None;
			world.View<cmp_GrassField>([&](Entity entity, cmp_GrassField& field)
				{
					if (!field.enabled) return;
					auto it = m_runtimes.find(KeyOf(entity));
					if (it == m_runtimes.end() || it->second.chunks.empty()) return;
					phases |= DrawPhase3D::Lit;
					if (field.castShadow) phases |= DrawPhase3D::Shadow;
				});
			return phases;
		}

		void PreDraw(World& world) override
		{
			++m_frame;
			const bool running = ParticleEmitterRuntime::ShouldRunGame() && !world.IsInitializationPass();
			// Play中はゲームの時間（ポーズで止まる）、Edit中は実時間で風を進め、配置の確認をしやすくする。
			const float realDt = std::clamp(ParticleEmitterRuntime::RealDeltaSeconds(), 0.0f, 0.1f);
			const float gameDt = running ? std::clamp(ParticleEmitterRuntime::GameplayDeltaSeconds(&world), 0.0f, 0.1f) : realDt;
			m_realTime += realDt;

			// プレイヤー（最初の1人）。
			bool hasPlayer = false;
			XMFLOAT3 playerPos(0.0f, 0.0f, 0.0f);
			if (running)
			{
				world.View<cmp_Player, TransformComponent>([&](Entity e, cmp_Player&, TransformComponent&)
					{
						if (hasPlayer) return;
						playerPos = ParticleEmitterRuntime::WorldPositionOf(world, e);
						hasPlayer = std::isfinite(playerPos.x) && std::isfinite(playerPos.y) && std::isfinite(playerPos.z);
					});
			}

			bool anyLoading = false;
			bool anyFirstBuildPending = false;
			// ロードバー用。最初の草ができるまでの進み具合（0..1）を、待っている草の平均で出す。
			float firstBuildProgressSum = 0.0f;
			int firstBuildProgressCount = 0;
			world.View<cmp_GrassField>([&](Entity entity, cmp_GrassField& field)
				{
					Runtime& rt = m_runtimes[KeyOf(entity)];
					rt.lastSeenFrame = m_frame;
					if (!field.enabled)
					{
						if (!rt.chunks.empty() || rt.phase != Phase::Idle) ReleaseRuntime(rt);
						field.debugStatus = "無効";
						return;
					}

					UpdateBuild(world, entity, field, rt, running);
					if (rt.phase != Phase::Ready) anyLoading = true;
					// 最初の草を作り終えるまで。床が見つからなかった時は、物理が出そろわないうちに調べたせいなら再試行も待つ。
					// 物理が全部そろった上で見つからない（そういう設定の草）なら、それ以上は待たない。
					if (!rt.everReady && rt.phase == Phase::Ready)
					{
						const bool physicsComplete = rt.physicsTotal > 0 && rt.builtPhysicsReady >= rt.physicsTotal;
						if (!rt.blades.empty() || physicsComplete || rt.emptyRetries >= kMaxEmptyRetries) rt.everReady = true;
					}
					// Edit中（ゲームを動かしていない）は待たせない。初期化パスの間も待たせ始める（幕が開くのを先に止める）。
					if (!rt.everReady && ParticleEmitterRuntime::ShouldRunGame())
					{
						anyFirstBuildPending = true;
						firstBuildProgressSum += FirstBuildProgress(rt);
						++firstBuildProgressCount;
					}
					UpdateWind(field, rt, gameDt);
					UpdatePlayer(field, rt, hasPlayer, playerPos, gameDt);

					field.debugBladeCount = static_cast<int>(rt.blades.size());
					field.debugChunkCount = static_cast<int>(rt.chunks.size());
					int active = 0;
					for (const auto& slot : rt.slots) if (slot.chunk >= 0) ++active;
					field.debugActiveChunks = active;
				});

			if (anyLoading) g_grassLoadingUntil = std::chrono::steady_clock::now() + kGrassLoadingHold;
			// 最初の草ができるまで、シーンの幕（ロード画面）を開けず、開始演出も始めさせない。
			// 以前は幕が開いてから草を作っていたため、初回起動では周回カメラが最初の視点で止まり（草待ち）、
			// 待ち切れずに動き出した後で草が突然生え、1フレームで全部調べる重い処理で演出の途中も固まっていた。
			if (anyFirstBuildPending)
			{
				const float progress = firstBuildProgressCount > 0
					? firstBuildProgressSum / static_cast<float>(firstBuildProgressCount)
					: 0.0f;
				SceneManager::Instance().HoldCurrentScenePresentation(&world, 0.5f, progress);
			}

			for (auto it = m_runtimes.begin(); it != m_runtimes.end();)
			{
				if (it->second.lastSeenFrame != m_frame) { ReleaseRuntime(it->second); it = m_runtimes.erase(it); }
				else ++it;
			}
		}

		void Draw(World& world) override
		{
			auto& shader = ShaderManager::Instance().Standard();
			const DrawPhase3D pass = world.GetCurrentDrawPass();
			const bool shadowPass = shader.IsShadowPass();
			if (shadowPass) { if ((pass & DrawPhase3D::Shadow) == DrawPhase3D::None) return; }
			else if ((pass & DrawPhase3D::Lit) == DrawPhase3D::None) return;

			XMFLOAT3 cameraPos(0.0f, 0.0f, 0.0f);
			const bool hasCamera = shader.TryGetSceneCameraPosition(cameraPos) &&
				std::isfinite(cameraPos.x) && std::isfinite(cameraPos.y) && std::isfinite(cameraPos.z);

			world.View<cmp_GrassField>([&](Entity entity, cmp_GrassField& field)
				{
					if (!field.enabled) return;
					if (shadowPass && !field.castShadow) return;
					auto it = m_runtimes.find(KeyOf(entity));
					if (it == m_runtimes.end()) return;
					Runtime& rt = it->second;
					if (rt.chunks.empty()) return;

					// 影は細かい草を遠くまで描いても見えないので、近くだけにする。
					const float maxDist = shadowPass ? (std::min)(field.drawDistance, 35.0f) : field.drawDistance;
					const float lodDistance = ResolveLodDistance(field);
					const float lodMinKeep = std::clamp(field.lodMinKeep, 0.02f, 1.0f);

					shader.SetMeshDeformParams(
						rt.deform0, rt.deform1, rt.deform2,
						XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f),
						rt.deform4,                            // 草専用の風: z=突風の帯の強さ, w=風下へのなびき
						// 草の間引き（連続LOD）: x=0（水面キラキラ無効）, y=全部描く距離, z=残す割合の下限, w=太らせる上限
						XMFLOAT4(0.0f, lodDistance, lodMinKeep, kLodMaxWiden),
						XMFLOAT4(2.0f, 1.0f, 1.7f, 1.0f));     // 高さ軸=Y、根元を固定。弧に近いカーブ（先ほど大きく動く）
					// 草は数が多いので、DXR反射（TLAS）には積まない。
					// モーションベクトルは描く区画すべてで出す。以前は 22m より遠くを止めていたが、
					// 突風の帯で先が十数cm動く草は 20〜60m 先でも数画素動くので、そこが FSR3 / フレーム生成の残像になっていた。
					// 間引き（LOD）で描く頂点が減ったので、全部の区画で出しても軽い。
					shader.PushDrawStateOverride(false, true);
					// 草は clip を使わない不透明物なので、Early-Z の PSO でほかの不透明物の後に描いてもらう
					// （隠れた画素のピクセルシェーダーを走らせない）。区画は手前から順に描き、草どうしの重なりも早く捨てる。
					shader.SetEarlyDepthOpaqueHint(true);

					// 矩形（XZ）＋高さ範囲までの距離の2乗（中心までだと、大きな区画の手前側が遠く扱いになって間引かれてしまう）。
					auto distSq = [&](float minX, float maxX, float minZ, float maxZ, float baseY, float height)
						{
							if (!hasCamera) return 0.0f;
							const float dx = (std::max)({ minX - cameraPos.x, 0.0f, cameraPos.x - maxX });
							const float dz = (std::max)({ minZ - cameraPos.z, 0.0f, cameraPos.z - maxZ });
							const float dy = (std::max)({ baseY - cameraPos.y, 0.0f, cameraPos.y - (baseY + height) });
							return dx * dx + dy * dy + dz * dz;
						};
					// いちばん近い点で必要な割合を満たす、いちばん粗い段（先頭から 1/2^level）を選ぶ。
					// それより遠い草むらはさらに少なくてよいので、シェーダーで残す草むらは必ずこの段に入っている。
					auto pickLevel = [&](const std::array<std::shared_ptr<Polygon3D>, kLodLevels>& lod, float d2)
						{
							int level = 0;
							if (hasCamera && lodDistance > 0.0f)
							{
								const float keep = std::clamp((lodDistance * lodDistance) / (std::max)(d2, 1.0e-4f), lodMinKeep, 1.0f);
								while (level + 1 < kLodLevels && lod[level + 1] && (1.0f / static_cast<float>(1 << (level + 1))) >= (std::min)(keep * 1.35f, 1.0f))
									++level;
							}
							return level;
						};

					// 描くもの（まとめ、または個別の区画）を集めて、カメラに近い順に並べる。
					// プレイヤーに押されている区画（動的メッシュ）を含むまとめだけは、区画ごとに描く。
					m_drawList.clear();
					m_drawList.reserve(rt.groups.size() + 32);
					const float maxDistSq = maxDist * maxDist;
					for (int gi = 0; gi < static_cast<int>(rt.groups.size()); ++gi)
					{
						const GroupRt& group = rt.groups[gi];
						const float gd2 = distSq(group.minX, group.maxX, group.minZ, group.maxZ, group.baseY, group.maxLocalHeight);
						if (gd2 > maxDistSq) continue;
						bool hasDynamic = false;
						for (int ci : group.chunks)
						{
							const ChunkRt& chunk = rt.chunks[ci];
							if (chunk.slot >= 0 && chunk.slot < static_cast<int>(rt.slots.size()) && rt.slots[chunk.slot].uploaded) { hasDynamic = true; break; }
						}
						if (!hasDynamic)
						{
							if (group.lod[0]) m_drawList.push_back({ gd2, gi, true });
							continue;
						}
						for (int ci : group.chunks)
						{
							const ChunkRt& chunk = rt.chunks[ci];
							const float d2 = distSq(chunk.minX, chunk.maxX, chunk.minZ, chunk.maxZ, chunk.baseY, chunk.maxLocalHeight);
							if (d2 > maxDistSq) continue;
							m_drawList.push_back({ d2, ci, false });
						}
					}
					if (hasCamera)
						std::sort(m_drawList.begin(), m_drawList.end(), [](const DrawItem& a, const DrawItem& b) { return a.d2 < b.d2; });

					for (uint32_t order = 0; order < static_cast<uint32_t>(m_drawList.size()); ++order)
					{
						const DrawItem& item = m_drawList[order];
						shader.SetDrawOrderHint(order + 1u);

						const Polygon3D* poly = nullptr;
						float baseY = 0.0f;
						if (item.isGroup)
						{
							const GroupRt& group = rt.groups[item.index];
							poly = group.lod[pickLevel(group.lod, item.d2)].get();
							baseY = group.baseY;
						}
						else
						{
							ChunkRt& chunk = rt.chunks[item.index];
							if (chunk.slot >= 0 && chunk.slot < static_cast<int>(rt.slots.size()))
							{
								SlotRt& slot = rt.slots[chunk.slot];
								if (slot.uploaded)
								{
									poly = slot.buffers[slot.current].get();
									slot.lastDrawnFrame[slot.current] = m_frame;
									baseY = chunk.baseY; // 動的メッシュは区画の根元が基準
								}
							}
							if (!poly && chunk.group >= 0)
							{
								poly = chunk.lod[pickLevel(chunk.lod, item.d2)].get();
								baseY = rt.groups[chunk.group].baseY; // 静的な区画はまとめのバッファの一部（まとめの根元が基準）
							}
						}
						if (!poly) continue;

						// 頂点のXZはワールド座標のまま作ってある（風の波が区画の境目で途切れないように）。高さだけ根元へ動かす。
						const XMMATRIX worldM = XMMatrixTranslation(0.0f, baseY, 0.0f);
						shader.DrawPolygon(*poly, worldM, XMFLOAT4(1.0f, 1.0f, 1.0f, 1.0f));
					}

					shader.SetDrawOrderHint(0);
					shader.SetEarlyDepthOpaqueHint(false);
					shader.PopDrawStateOverride(false, true);
					shader.ClearMeshDeformParams();
				});
		}

	private:
		enum class Phase { Idle, Waiting, Scanning, Meshing, Ready };

		struct ChunkRt
		{
			float baseY = 0.0f;
			float minX = 0.0f, maxX = 0.0f, minZ = 0.0f, maxZ = 0.0f;
			float maxLocalHeight = 0.0f;
			uint32_t first = 0, count = 0;
			// lod[0] = 全部の草むら。lod[k] = 先頭（ランクの小さい順）1/2^k の草むらだけを描く、lod[0] とバッファを共有するビュー。
			// まとめ（GroupRt）のバッファを共有し、インデックスの「区画ごとの並び」の範囲だけを描くビュー。
			std::array<std::shared_ptr<Polygon3D>, kLodLevels> lod{};
			int group = -1;
			int slot = -1;
			std::vector<XMFLOAT2> bend;
			std::vector<XMFLOAT2> bendVel;
			std::vector<XMFLOAT2> trail;          // 踏まれた跡（倒れたまま、ゆっくり戻る目標）
		};

		// 描画のまとめ（kGroupSize 四方の区画をまとめたもの）。
		struct GroupRt
		{
			float baseY = 0.0f;
			float minX = 0.0f, maxX = 0.0f, minZ = 0.0f, maxZ = 0.0f;
			float maxLocalHeight = 0.0f;
			std::vector<int> chunks;
			std::shared_ptr<Polygon3D> mesh;                      // バッファの持ち主（直接は描かない）
			std::array<std::shared_ptr<Polygon3D>, kLodLevels> lod{}; // ランク順の並びの先頭 1/2^k
		};

		struct SlotRt
		{
			std::array<std::shared_ptr<Polygon3D>, kDynamicBufferCount> buffers{};
			std::array<int, kDynamicBufferCount> indexChunk{};  // そのバッファにどの区画のインデックスが入っているか
			std::array<uint64_t, kDynamicBufferCount> lastDrawnFrame{}; // そのバッファを最後に描いたフレーム
			bool dirty = false;                    // まだ送れていない形の変化がある
			int chunk = -1;
			int current = 0;
			bool uploaded = false;
			// 曲がっていない草むらの頂点（区画を受け持った時に一度だけ作る）と、毎フレーム書き換える作業用の頂点。
			// 動いている草むらだけ作り直し、止まった草むらは baseVerts から戻すので、全頂点の計算をしなくて済む。
			std::vector<SimpleVertex> baseVerts;
			std::vector<SimpleVertex> workVerts;
			std::vector<SimpleVertex> scratch;     // 草むら1つ分の作業用
			std::vector<uint32_t> indices;
			std::vector<uint32_t> clumpFirstVert;  // 区画内の草むら i の最初の頂点
			std::vector<uint8_t> clumpBent;        // 前のフレームで曲がっていたか
			std::vector<uint8_t> clumpHasOffset;   // 頂点に「前のフレームとの差」が入っている（次に止まったら 0 に戻す）
			// 書き換えた草むらだけを各バッファへ送る。bit k = バッファ k へまだ送っていない。
			// 以前は形が変わるたびに区画の全頂点（と CPU 側の写し）を送り直していた。
			std::vector<uint8_t> clumpPending;
			std::vector<uint32_t> pendingList;     // clumpPending が 0 でない草むら
		};

		struct Runtime
		{
			uint64_t lastSeenFrame = 0;
			Phase phase = Phase::Idle;
			uint64_t builtSignature = 0;
			uint64_t pendingSignature = 0;
			float pendingSince = 0.0f;
			int waitFrames = 0;
			int emptyRetries = 0;
			float retryAt = 0.0f;
			bool lastRunning = false;
			int physicsTotal = -1, physicsReady = -1, physicsStableFrames = 0;
			float waitStartedAt = 0.0f;
			int builtPhysicsReady = 0;
			bool fromCache = false;
			uint64_t cacheKey = 0;
			int recheckCountdown = 0;
			// このシーンで、一度でも草を作り終えたか。作り終えるまではロード画面を開けずに待たせる。
			// 作り終えた後の作り直し（エディターでの調整など）では待たせない（プレイヤーが止まるため）。
			bool everReady = false;
			// 調べた結果の内訳（ログ用）。
			int diagCellsHit = 0, diagRejectNormal = 0, diagRejectInside = 0, diagRejectMoving = 0, diagRejectClearance = 0;
			int diagBladeRayMiss = 0, diagBladeRejected = 0, diagRejectSurface = 0;
			// 土台とみなしたコライダー（mainSurfaceOnly の時だけ使う）。
			bool surveyed = false;
			std::unordered_set<uint64_t> allowedSurfaces;

			// 調べている間だけ使う。
			cmp_GrassField params;
			XMFLOAT3 center{};
			int cellsX = 0, cellsZ = 0;
			int scanCursor = 0;
			bool hitCap = false;
			std::unordered_map<uint64_t, int> chunkLookup;
			std::vector<std::vector<Blade>> scanChunks;
			std::vector<float> scanChunkBaseY;
			size_t scanBladeCount = 0;

			std::vector<Blade> blades;
			std::vector<ChunkRt> chunks;
			std::vector<GroupRt> groups;
			int meshCursor = 0;
			uint32_t maxBladesPerChunk = 0;
			size_t maxChunkVerts = 0, maxChunkIndices = 0; // 動的メッシュのバッファの大きさ（メッシュを作る時に決める）
			std::vector<SlotRt> slots;
			XMFLOAT3 rootColor{}, tipColor{};
			float invWindHeight = 0.0f;            // 1 / 揺れの基準の高さ（草むらの一番高いくらい）。メッシュを作る時に決める

			// 風
			float windTime = 0.0f;
			float prevWindTime = 0.0f;
			float timeScale = 1.0f;
			bool windDirInit = false;
			float windDirX = 1.0f, windDirZ = 0.0f;
			XMFLOAT4 deform0{}, deform1{}, deform2{}, deform4{};

			// プレイヤー
			bool hasPrevPlayer = false;
			XMFLOAT3 playerPos{};
			XMFLOAT2 playerVel{};
		};

		static uint64_t KeyOf(Entity e) { return (static_cast<uint64_t>(e.index) << 32) | e.generation; }

		// 作り終えた草のメッシュ（最近の数フィールド分）。リトライでシーンを読み直すと System も作り直されるので、
		// 同じ配置（cacheKey が同じ）ならここから GPU メッシュごと使い回し、作り直しの停止（0.2〜0.6秒）を無くす。
		// 1シーンに草フィールドが複数ある（タイトルなど）ので、数件まで持つ。
		struct BuiltSnapshot
		{
			uint64_t key = 0;
			uint64_t lastUsed = 0;
			std::vector<Blade> blades;
			std::vector<ChunkRt> chunks;
			std::vector<GroupRt> groups;
			uint32_t maxBladesPerChunk = 0;
			size_t maxChunkVerts = 0, maxChunkIndices = 0;
			float invWindHeight = 0.0f;
			bool hitCap = false;
		};
		static constexpr size_t kMaxBuiltCacheEntries = 4;
		static std::vector<BuiltSnapshot>& BuiltCache()
		{
			static std::vector<BuiltSnapshot> s_cache;
			return s_cache;
		}
		static uint64_t NextBuiltCacheStamp()
		{
			static uint64_t s_stamp = 0;
			return ++s_stamp;
		}

		static void ReleaseSnapshot(BuiltSnapshot& snap)
		{
			for (auto& chunk : snap.chunks) for (auto& m : chunk.lod) DeferReleasePolygon(m);
			for (auto& group : snap.groups)
			{
				for (auto& m : group.lod) DeferReleasePolygon(m);
				DeferReleasePolygon(group.mesh);
			}
		}

		static void StoreBuiltCache(const Runtime& rt)
		{
			if (rt.cacheKey == 0 || rt.blades.empty() || rt.groups.empty()) return;
			auto& cache = BuiltCache();
			// 同じ key の古い分と、上限を超えた分（最後に使ったのが一番古いもの）を捨てる。
			for (auto it = cache.begin(); it != cache.end();)
			{
				if (it->key == rt.cacheKey) { ReleaseSnapshot(*it); it = cache.erase(it); }
				else ++it;
			}
			while (cache.size() >= kMaxBuiltCacheEntries)
			{
				auto oldest = std::min_element(cache.begin(), cache.end(),
					[](const BuiltSnapshot& a, const BuiltSnapshot& b) { return a.lastUsed < b.lastUsed; });
				ReleaseSnapshot(*oldest);
				cache.erase(oldest);
			}
			BuiltSnapshot snap;
			snap.key = rt.cacheKey;
			snap.lastUsed = NextBuiltCacheStamp();
			snap.blades = rt.blades;
			snap.chunks = rt.chunks;
			for (ChunkRt& c : snap.chunks)
			{
				c.slot = -1;
				c.bend.clear(); c.bendVel.clear(); c.trail.clear();
			}
			snap.groups = rt.groups;
			snap.maxBladesPerChunk = rt.maxBladesPerChunk;
			snap.maxChunkVerts = rt.maxChunkVerts;
			snap.maxChunkIndices = rt.maxChunkIndices;
			snap.invWindHeight = rt.invWindHeight;
			snap.hitCap = rt.hitCap;
			cache.push_back(std::move(snap));
		}

		static bool RestoreBuiltCache(Runtime& rt)
		{
			if (rt.cacheKey == 0) return false;
			for (BuiltSnapshot& snap : BuiltCache())
			{
				if (snap.key != rt.cacheKey) continue;
				snap.lastUsed = NextBuiltCacheStamp();
				rt.blades = snap.blades;
				rt.chunks = snap.chunks;
				rt.groups = snap.groups;
				rt.maxBladesPerChunk = snap.maxBladesPerChunk;
				rt.maxChunkVerts = snap.maxChunkVerts;
				rt.maxChunkIndices = snap.maxChunkIndices;
				rt.invWindHeight = snap.invWindHeight;
				rt.hitCap = snap.hitCap;
				rt.meshCursor = static_cast<int>(rt.groups.size());
				return true;
			}
			return false;
		}

		// 全部の草むらを描く距離。自動なら、kLodAutoRefDistance の所で画面上の密度が約 kLodAutoRefDensity 株/㎡ になるように決める
		// （残す割合は (d0/距離)^2 なので、d0 = 基準距離 * sqrt(基準密度 / 密度)）。
		static float ResolveLodDistance(const cmp_GrassField& f)
		{
			if (f.lodDistance > 0.0f) return f.lodDistance;
			const float density = (std::max)(f.density, 0.01f);
			return std::clamp(kLodAutoRefDistance * std::sqrt(kLodAutoRefDensity / density), 4.0f, 60.0f);
		}

		static float ClumpRank(uint32_t i, uint32_t count)
		{
			return (static_cast<float>(i) + 0.5f) / static_cast<float>((std::max)(count, 1u));
		}

		static uint64_t Signature(const cmp_GrassField& f, const XMFLOAT3& center)
		{
			uint64_t h = 1469598103934665603ull;
			const int cx = static_cast<int>(std::lround(center.x * 100.0f));
			const int cy = static_cast<int>(std::lround(center.y * 100.0f));
			const int cz = static_cast<int>(std::lround(center.z * 100.0f));
			h = FnvValue(h, cx); h = FnvValue(h, cy); h = FnvValue(h, cz);
			h = FnvValue(h, f.areaHalfX); h = FnvValue(h, f.areaHalfZ);
			h = FnvValue(h, f.scanUp); h = FnvValue(h, f.scanDown);
			h = FnvValue(h, f.density); h = FnvValue(h, f.maxBlades);
			h = FnvValue(h, f.minGroundNormalY); h = FnvValue(h, f.groundOnlyType); h = FnvValue(h, f.mainSurfaceOnly); h = FnvValue(h, f.seed);
			h = FnvValue(h, f.bladeHeight); h = FnvValue(h, f.bladeHeightJitter);
			h = FnvValue(h, f.bladeWidth); h = FnvValue(h, f.bladeLean);
			h = FnvValue(h, f.rootColor); h = FnvValue(h, f.tipColor); h = FnvValue(h, f.colorJitter);
			return h;
		}

		void ReleaseRuntime(Runtime& rt)
		{
			for (auto& chunk : rt.chunks) for (auto& m : chunk.lod) DeferReleasePolygon(m);
			for (auto& group : rt.groups)
			{
				for (auto& m : group.lod) DeferReleasePolygon(m);
				DeferReleasePolygon(group.mesh);
			}
			rt.groups.clear();
			for (auto& slot : rt.slots) for (auto& b : slot.buffers) DeferReleasePolygon(b);
			rt.chunks.clear();
			rt.slots.clear();
			rt.blades.clear();
			rt.scanChunks.clear();
			rt.scanChunkBaseY.clear();
			rt.chunkLookup.clear();
			rt.scanBladeCount = 0;
			rt.phase = Phase::Idle;
			rt.builtSignature = 0;
		}

		// ---------------------------------------------------------------
		// 配置（床を調べて葉を並べ、区画ごとのメッシュを作る）
		// ---------------------------------------------------------------
		// 静的なコライダーの配置（位置・回転・大きさ）から作る指紋。ステージを作り変えたらキャッシュを使わない。
		static uint64_t CollidersFingerprint(World& world)
		{
			uint64_t h = 1469598103934665603ull;
			int count = 0;
			world.View<cmp_Collider, TransformComponent>([&](Entity, cmp_Collider& c, TransformComponent& tr)
				{
					if (c.bodyMode != ColliderBodyMode::Static) return;
					++count;
					for (int r = 0; r < 4; ++r)
						for (int k = 0; k < 4; ++k)
						{
							const float v = tr.world.m[r][k];
							const int q = std::isfinite(v) ? static_cast<int>(std::lround(v * 200.0f)) : 0;
							h = FnvValue(h, q);
						}
				});
			return FnvValue(h, count);
		}

		static std::filesystem::path CachePath(uint64_t key)
		{
			char name[64];
			std::snprintf(name, sizeof(name), "grass_%016llx.bin", static_cast<unsigned long long>(key));
			return std::filesystem::path(kCacheDir) / name;
		}

		struct CacheChunk
		{
			float baseY, minX, maxX, minZ, maxZ, maxLocalHeight;
			uint32_t first, count;
		};

		static bool LoadCache(Runtime& rt)
		{
			std::error_code ec;
			const auto path = CachePath(rt.cacheKey);
			if (!std::filesystem::exists(path, ec)) return false;
			std::ifstream in(path, std::ios::binary);
			if (!in) return false;
			uint32_t magic = 0, version = 0, bladeCount = 0, chunkCount = 0, maxPerChunk = 0, hitCap = 0;
			uint64_t key = 0;
			in.read(reinterpret_cast<char*>(&magic), 4);
			in.read(reinterpret_cast<char*>(&version), 4);
			in.read(reinterpret_cast<char*>(&key), 8);
			in.read(reinterpret_cast<char*>(&bladeCount), 4);
			in.read(reinterpret_cast<char*>(&chunkCount), 4);
			in.read(reinterpret_cast<char*>(&maxPerChunk), 4);
			in.read(reinterpret_cast<char*>(&hitCap), 4);
			if (!in || magic != kCacheMagic || version != kCacheVersion || key != rt.cacheKey) return false;
			if (bladeCount > static_cast<uint32_t>(kAbsoluteMaxBlades) || chunkCount > bladeCount + 1) return false;

			std::vector<CacheChunk> chunks(chunkCount);
			std::vector<Blade> blades(bladeCount);
			if (chunkCount) in.read(reinterpret_cast<char*>(chunks.data()), static_cast<std::streamsize>(chunks.size() * sizeof(CacheChunk)));
			if (bladeCount) in.read(reinterpret_cast<char*>(blades.data()), static_cast<std::streamsize>(blades.size() * sizeof(Blade)));
			if (!in) return false;

			rt.blades = std::move(blades);
			rt.chunks.clear();
			rt.chunks.reserve(chunks.size());
			for (const CacheChunk& cc : chunks)
			{
				if (static_cast<uint64_t>(cc.first) + cc.count > rt.blades.size()) { rt.blades.clear(); rt.chunks.clear(); return false; }
				ChunkRt c;
				c.baseY = cc.baseY; c.minX = cc.minX; c.maxX = cc.maxX; c.minZ = cc.minZ; c.maxZ = cc.maxZ;
				c.maxLocalHeight = cc.maxLocalHeight; c.first = cc.first; c.count = cc.count;
				rt.chunks.push_back(std::move(c));
			}
			rt.maxBladesPerChunk = maxPerChunk;
			rt.hitCap = hitCap != 0;
			return true;
		}

		static void SaveCache(const Runtime& rt)
		{
			std::error_code ec;
			std::filesystem::create_directories(kCacheDir, ec);
			const auto path = CachePath(rt.cacheKey);
			const auto tmp = std::filesystem::path(path).concat(".tmp");
			{
				std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
				if (!out) return;
				const uint32_t magic = kCacheMagic, version = kCacheVersion;
				const uint32_t bladeCount = static_cast<uint32_t>(rt.blades.size());
				const uint32_t chunkCount = static_cast<uint32_t>(rt.chunks.size());
				const uint32_t hitCap = rt.hitCap ? 1u : 0u;
				out.write(reinterpret_cast<const char*>(&magic), 4);
				out.write(reinterpret_cast<const char*>(&version), 4);
				out.write(reinterpret_cast<const char*>(&rt.cacheKey), 8);
				out.write(reinterpret_cast<const char*>(&bladeCount), 4);
				out.write(reinterpret_cast<const char*>(&chunkCount), 4);
				out.write(reinterpret_cast<const char*>(&rt.maxBladesPerChunk), 4);
				out.write(reinterpret_cast<const char*>(&hitCap), 4);
				for (const ChunkRt& c : rt.chunks)
				{
					const CacheChunk cc{ c.baseY, c.minX, c.maxX, c.minZ, c.maxZ, c.maxLocalHeight, c.first, c.count };
					out.write(reinterpret_cast<const char*>(&cc), sizeof(cc));
				}
				if (!rt.blades.empty())
					out.write(reinterpret_cast<const char*>(rt.blades.data()), static_cast<std::streamsize>(rt.blades.size() * sizeof(Blade)));
				if (!out) return;
			}
			std::filesystem::rename(tmp, path, ec);
			if (ec) std::filesystem::remove(tmp, ec);
		}

		// 静的な床・壁のコライダーのうち、物理のボディがもう作られている数。
		// 無効なコライダーと時の足場は数えない。時の足場は消えている間コライダーが無効で、ボディが作られることは無いため、
		// 数に入れると「全部そろうまで待つ」が終わらず、待ち時間の上限（30秒）までロード画面が開かない。
		// 足場の上には草を生やさない（IsMovingSurface）ので、待たなくても結果は変わらない。
		static void CountStaticBodies(World& world, int& total, int& ready)
		{
			total = 0; ready = 0;
			auto* physics = world.GetSystem<sys_PhysicsCollider>();
			world.View<cmp_Collider>([&](Entity e, cmp_Collider& c)
				{
					if (c.bodyMode != ColliderBodyMode::Static) return;
					if (!c.enabled || world.Get<cmp_TimePhasePlatform>(e)) return;
					++total;
					if (physics && physics->GetBodyId(e) != 0) ++ready;
				});
		}

		void UpdateBuild(World& world, Entity entity, cmp_GrassField& field, Runtime& rt, bool running)
		{
			const XMFLOAT3 center = ParticleEmitterRuntime::WorldPositionOf(world, entity);
			if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z)) return;
			const uint64_t sig = Signature(field, center);

			bool startNow = false;
			if (field.requestRebuild)
			{
				field.requestRebuild = false;
				startNow = true;
			}
			else if (rt.phase == Phase::Idle)
			{
				startNow = true;
			}
			else if (sig != rt.builtSignature)
			{
				// エディターでスライダーを動かしている間は毎フレーム調べ直さず、止まってから作り直す。
				if (sig != rt.pendingSignature) { rt.pendingSignature = sig; rt.pendingSince = m_realTime; }
				else if (m_realTime - rt.pendingSince >= kRebuildDebounceSeconds) startNow = true;
			}

			// Play開始の瞬間に物理が作り直されるので、Playに入ったら必ず調べ直す。
			if (running != rt.lastRunning)
			{
				rt.lastRunning = running;
				if (running && rt.phase != Phase::Idle && !rt.fromCache) { startNow = true; rt.emptyRetries = 0; }
			}
			// 調べた後でコライダーが増えた（読み込みが遅れていた床がある）なら、調べ直す。
			if (!startNow && !rt.fromCache && (rt.phase == Phase::Ready || rt.phase == Phase::Meshing) && --rt.recheckCountdown <= 0)
			{
				rt.recheckCountdown = 30;
				int total = 0, ready = 0;
				CountStaticBodies(world, total, ready);
				if (ready > rt.builtPhysicsReady) startNow = true;
			}
			if (!startNow && rt.phase == Phase::Ready && rt.blades.empty() &&
				rt.emptyRetries < kMaxEmptyRetries && m_realTime >= rt.retryAt)
			{
				startNow = true;
			}

			if (startNow) BeginBuild(world, field, rt, center, sig);

			if (rt.phase == Phase::Waiting)
			{
				int total = 0, ready = 0;
				CountStaticBodies(world, total, ready);
				if (total != rt.physicsTotal || ready != rt.physicsReady)
				{
					rt.physicsTotal = total;
					rt.physicsReady = ready;
					rt.physicsStableFrames = 0;
				}
				else ++rt.physicsStableFrames;
				if (rt.waitFrames > 0) --rt.waitFrames;

				const bool allReady = (ready >= total);
				const bool timedOut = (m_realTime - rt.waitStartedAt) >= kPhysicsWaitTimeoutSeconds;
				if (rt.waitFrames <= 0 && rt.physicsStableFrames >= kPhysicsStableFrames && (allReady || timedOut))
				{
					if (!allReady)
						Debug::Logger::Instance().Warn("Grass", "cmp_GrassField: コライダー %d / %d のまま %.0f 秒たったので、待つのをやめて草を作ります",
							ready, total, kPhysicsWaitTimeoutSeconds);
					rt.builtPhysicsReady = ready;
					rt.recheckCountdown = 30;
					rt.phase = Phase::Scanning;
				}
				field.debugScanProgress = 0.0f;
				field.debugStatus = "物理の準備を待っています（コライダー " + std::to_string(ready) + " / " + std::to_string(total) + "）";
				return;
			}
			if (rt.phase == Phase::Scanning)
			{
				// 調べるのは一度きりなので、途中から草が生えてくるより、1フレームで全部調べる（キャッシュが無い初回だけ）。
				StepScan(world, rt, 1000.0);
				const int total = (std::max)(1, rt.cellsX * rt.cellsZ);
				field.debugScanProgress = static_cast<float>(rt.scanCursor) / static_cast<float>(total);
				field.debugStatus = "床を調べています";
				if (rt.scanCursor >= total) FinishScan(rt);
			}
			if (rt.phase == Phase::Meshing)
			{
				field.debugScanProgress = 1.0f;
				StepMeshing(rt, 1 << 30);
				field.debugStatus = "メッシュを作っています";
			}
			if (rt.phase == Phase::Ready)
			{
				field.debugScanProgress = 1.0f;
				if (rt.blades.empty())
				{
					field.debugStatus = "床が見つかりません（範囲・タイプ・傾きを確認してください）";
				}
				else
				{
					field.debugStatus = rt.hitCap ? "本数の上限に達したので、一部の床には生えていません" : "";
				}
			}
		}

		void BeginBuild(World& world, const cmp_GrassField& field, Runtime& rt, const XMFLOAT3& center, uint64_t sig)
		{
			const int retries = rt.emptyRetries;
			const bool wasEmptyRetry = (rt.phase == Phase::Ready && rt.blades.empty());
			ReleaseRuntime(rt);
			rt.emptyRetries = wasEmptyRetry ? retries + 1 : 0;
			rt.retryAt = m_realTime + kEmptyRetrySeconds;
			rt.params = field;
			rt.center = center;
			rt.builtSignature = sig;
			rt.pendingSignature = sig;
			rt.cellsX = (std::max)(1, static_cast<int>(std::ceil(field.areaHalfX * 2.0f / kCellSize)));
			rt.cellsZ = (std::max)(1, static_cast<int>(std::ceil(field.areaHalfZ * 2.0f / kCellSize)));
			rt.scanCursor = 0;
			rt.hitCap = false;
			rt.meshCursor = 0;
			rt.maxBladesPerChunk = 0;
			rt.maxChunkVerts = 0;
			rt.maxChunkIndices = 0;
			rt.rootColor = field.rootColor;
			rt.tipColor = field.tipColor;
			rt.waitFrames = kStartDelayFrames;
			rt.physicsTotal = -1;
			rt.physicsReady = -1;
			rt.physicsStableFrames = 0;
			rt.waitStartedAt = m_realTime;
			rt.diagCellsHit = rt.diagRejectNormal = rt.diagRejectInside = rt.diagRejectMoving = rt.diagRejectClearance = 0;
			rt.diagBladeRayMiss = rt.diagBladeRejected = rt.diagRejectSurface = 0;
			rt.surveyed = false;
			rt.allowedSurfaces.clear();
			rt.fromCache = false;
			rt.cacheKey = FnvValue(sig, CollidersFingerprint(world));
			if (RestoreBuiltCache(rt))
			{
				rt.fromCache = true;
				rt.phase = Phase::Ready;
				return;
			}
			if (LoadCache(rt))
			{
				rt.fromCache = true;
				rt.meshCursor = 0;
				rt.phase = Phase::Meshing;
				return;
			}
			rt.phase = Phase::Waiting;
		}

		// 最初の草ができるまでの進み具合（ロードバー用の目安）。
		// 物理コライダー待ち 5..50%、床の走査 50..85%、メッシュ作成 85..100%。
		static float FirstBuildProgress(const Runtime& rt)
		{
			const auto ratio = [](int done, int total)
			{
				if (total <= 0) return 0.0f;
				return (std::clamp)(static_cast<float>(done) / static_cast<float>(total), 0.0f, 1.0f);
			};
			switch (rt.phase)
			{
			case Phase::Idle:     return 0.0f;
			case Phase::Waiting:  return 0.05f + 0.45f * ratio(rt.physicsReady, rt.physicsTotal);
			case Phase::Scanning: return 0.50f + 0.35f * ratio(rt.scanCursor, rt.cellsX * rt.cellsZ);
			case Phase::Meshing:  return 0.85f + 0.15f * ratio(rt.meshCursor, static_cast<int>(rt.groups.size()));
			case Phase::Ready:    return rt.everReady ? 1.0f : 0.95f;
			}
			return 0.0f;
		}

		static bool RaycastGround(const XMFLOAT3& from, const XMFLOAT3& to, bool groundOnly, Physics::RaycastHit& hit)
		{
			using namespace Physics;
			hit = RaycastHit{};
			// 足場は Ground だけとは限らない（塔の上の床・段などは Default / Bump のことがある）。
			// トリガー（Trigger グループ）とプレイヤー・敵・アイテムには当てない。
			const CollisionGroup groupMask = CollisionGroup::Default | CollisionGroup::Static;
			const uint32_t typeMask = groundOnly
				? ToTypeMask(CollisionType::Ground)
				: (ToTypeMask(CollisionType::Ground) | ToTypeMask(CollisionType::Default) | ToTypeMask(CollisionType::Bump));
			if (!PhysicsWorld::Instance().Raycast(from, to, hit, groupMask, typeMask) || !hit.hit) return false;
			return std::isfinite(hit.point.x) && std::isfinite(hit.point.y) && std::isfinite(hit.point.z) &&
				std::isfinite(hit.normal.y);
		}

		// 動く壁・動く床・出入りする足場・鎖の箱・成長する木など、後で位置や形が変わる物か（親もたどる）。
		// 配置は最初に一度だけ調べるので、こういう物の上に生やすと草だけ宙に残ってしまう。
		static bool IsMovingSurface(World& world, void* user)
		{
			Entity e = sys_PhysicsCollider::DecodeEntity(user);
			for (int depth = 0; depth < 16 && e.IsValid() && world.IsAlive(e); ++depth)
			{
				if (world.Get<cmp_MovingWall>(e) || world.Get<cmp_OffsetMover>(e) || world.Get<cmp_TimePhasePlatform>(e) ||
					world.Get<cmp_TreeGrowth>(e) || world.Get<cmp_ChainLock>(e))
					return true;
				if (const auto* collider = world.Get<cmp_Collider>(e))
				{
					if (collider->bodyMode == ColliderBodyMode::Kinematic || collider->bodyMode == ColliderBodyMode::Dynamic) return true;
				}
				const auto* tr = world.Get<TransformComponent>(e);
				if (!tr || !tr->hasParent || !tr->parent.IsValid() || tr->parent == e) break;
				e = tr->parent;
			}
			return false;
		}

		static uint64_t SurfaceKey(void* user)
		{
			const Entity e = sys_PhysicsCollider::DecodeEntity(user);
			return e.IsValid() ? KeyOf(e) : ~0ull;
		}

		static bool SurfaceAllowed(const Runtime& rt, void* user)
		{
			if (!rt.params.mainSurfaceOnly) return true;
			return rt.allowedSurfaces.count(SurfaceKey(user)) != 0;
		}

		// 土台を見つける。範囲を粗く（升目2つおきに）上から調べ、上向きの床として当たった回数をコライダーごとに数える。
		// 一番多く当たった物（＝一番広い床）が土台。壁・柱の上面は細いので、当たる回数がずっと少ない。
		void SurveySurfaces(World& world, Runtime& rt)
		{
			rt.surveyed = true;
			rt.allowedSurfaces.clear();
			if (!rt.params.mainSurfaceOnly) return;

			const cmp_GrassField& p = rt.params;
			const float top = rt.center.y + p.scanUp;
			const float bottom = rt.center.y - p.scanDown;
			const float minX = rt.center.x - p.areaHalfX;
			const float minZ = rt.center.z - p.areaHalfZ;
			std::unordered_map<uint64_t, int> counts;
			for (int iz = 0; iz < rt.cellsZ; iz += 2)
			{
				for (int ix = 0; ix < rt.cellsX; ix += 2)
				{
					const float cx = minX + (ix + 0.5f) * kCellSize;
					const float cz = minZ + (iz + 0.5f) * kCellSize;
					float fromY = top;
					for (int layer = 0; layer < kMaxLayersPerCell && fromY > bottom; ++layer)
					{
						Physics::RaycastHit hit;
						if (!RaycastGround(XMFLOAT3(cx, fromY, cz), XMFLOAT3(cx, bottom, cz), p.groundOnlyType, hit)) break;
						const bool startedInside = (fromY - hit.point.y) < 0.02f;
						if (!startedInside && std::fabs(hit.normal.y) >= p.minGroundNormalY && !IsMovingSurface(world, hit.user))
							++counts[SurfaceKey(hit.user)];
						fromY = hit.point.y - 0.25f;
					}
				}
			}
			int best = 0;
			for (const auto& [key, n] : counts) if (key != ~0ull) best = (std::max)(best, n);
			if (best <= 0) return;
			const int threshold = (std::max)(1, static_cast<int>(std::ceil(best * 0.3f)));
			for (const auto& [key, n] : counts)
				if (key != ~0ull && n >= threshold) rt.allowedSurfaces.insert(key);
		}

		void StepScan(World& world, Runtime& rt, double budgetMs)
		{
			const cmp_GrassField& p = rt.params;
			const auto start = std::chrono::steady_clock::now();
			const int total = rt.cellsX * rt.cellsZ;
			const int maxBlades = std::clamp(p.maxBlades, 0, kAbsoluteMaxBlades);
			const float top = rt.center.y + p.scanUp;
			const float bottom = rt.center.y - p.scanDown;
			const float minX = rt.center.x - p.areaHalfX;
			const float minZ = rt.center.z - p.areaHalfZ;
			// 長い草が天井や張り出しにめり込まないよう、草むらの高さぶんの空きを確かめる（高すぎる所は低めの天井でも諦める）。
			const float clearance = std::clamp(p.bladeHeight * 1.05f, 0.2f, 1.6f);
			const float cellArea = kCellSize * kCellSize;
			if (!rt.surveyed) SurveySurfaces(world, rt);

			int processed = 0;
			while (rt.scanCursor < total)
			{
				if ((processed & 15) == 15)
				{
					const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
					if (ms >= budgetMs) break;
				}
				++processed;

				const int ix = rt.scanCursor % rt.cellsX;
				const int iz = rt.scanCursor / rt.cellsX;
				++rt.scanCursor;
				if (static_cast<int>(rt.scanBladeCount) >= maxBlades) { rt.hitCap = rt.hitCap || maxBlades > 0; continue; }

				const float cellX0 = minX + ix * kCellSize;
				const float cellZ0 = minZ + iz * kCellSize;
				const float cx = cellX0 + kCellSize * 0.5f;
				const float cz = cellZ0 + kCellSize * 0.5f;

				// 上から下へ。床に当たったら、その床の下からもう一度飛ばして重なった床も調べる。
				float fromY = top;
				for (int layer = 0; layer < kMaxLayersPerCell && fromY > bottom; ++layer)
				{
					Physics::RaycastHit hit;
					if (!RaycastGround(XMFLOAT3(cx, fromY, cz), XMFLOAT3(cx, bottom, cz), p.groundOnlyType, hit)) break;
					const float groundY = hit.point.y;
					const bool startedInside = (fromY - groundY) < 0.02f; // 物の中から飛ばした（その場で当たった）
					const float nextFrom = groundY - 0.25f;
					++rt.diagCellsHit;

					// 上から下へ飛ばしたレイなので、当たった面は上を向いている。
					// メッシュの面の向き（巻き方向）が逆のモデルでは法線が下向きで返るので、絶対値で見る。
					if (startedInside) ++rt.diagRejectInside;
					else if (std::fabs(hit.normal.y) < p.minGroundNormalY) ++rt.diagRejectNormal;
					else if (IsMovingSurface(world, hit.user)) ++rt.diagRejectMoving;
					else if (!SurfaceAllowed(rt, hit.user)) ++rt.diagRejectSurface; // 壁・柱・飾りの上面
					else
					{
						// 葉が壁や天井にめり込まないよう、床の上に空きがあるか確かめる。
						Physics::RaycastHit up;
						const bool blocked = RaycastGround(XMFLOAT3(cx, groundY + 0.03f, cz), XMFLOAT3(cx, groundY + clearance, cz), false, up);
						if (blocked) ++rt.diagRejectClearance;
						else ScatterCell(world, rt, ix, iz, layer, cellX0, cellZ0, groundY, cellArea, maxBlades);
					}
					fromY = nextFrom;
				}
			}
		}

		void ScatterCell(World& world, Runtime& rt, int ix, int iz, int layer, float cellX0, float cellZ0, float groundY, float cellArea, int maxBlades)
		{
			const cmp_GrassField& p = rt.params;
			std::mt19937 rng(HashCell(ix, iz, layer, p.seed));
			std::uniform_real_distribution<float> u01(0.0f, 1.0f);

			const float expected = (std::max)(0.0f, p.density) * cellArea;
			int count = static_cast<int>(expected);
			if (u01(rng) < expected - static_cast<float>(count)) ++count;

			for (int i = 0; i < count; ++i)
			{
				if (static_cast<int>(rt.scanBladeCount) >= maxBlades) { rt.hitCap = true; return; }
				const float x = cellX0 + u01(rng) * kCellSize;
				const float z = cellZ0 + u01(rng) * kCellSize;
				const float r0 = u01(rng), r1 = u01(rng), r2 = u01(rng), r3 = u01(rng), r4 = u01(rng), r5 = u01(rng), r6 = u01(rng);

				// 葉ごとに短いレイで根元を決める。床の端からはみ出す葉はここで落ちる。
				Physics::RaycastHit hit;
				const float fromY = groundY + 0.25f;
				if (!RaycastGround(XMFLOAT3(x, fromY, z), XMFLOAT3(x, groundY - 0.35f, z), p.groundOnlyType, hit)) { ++rt.diagBladeRayMiss; continue; }
				if (fromY - hit.point.y < 0.02f ||                      // 小さな物の中
					std::fabs(hit.point.y - groundY) > 0.3f ||           // 段差の別の面
					std::fabs(hit.normal.y) < p.minGroundNormalY ||
					!SurfaceAllowed(rt, hit.user) ||
					IsMovingSurface(world, hit.user))
				{
					++rt.diagBladeRejected;
					continue;
				}

				Blade b;
				b.root = XMFLOAT3(x, hit.point.y - 0.01f, z); // 少し沈めて、根元の隙間を見せない

				// 草むらのまだら。低い所と高い所がゆるやかに入れ替わる。
				const float patch = ValueNoise(x * 0.32f, z * 0.32f, p.seed) * 0.6f + ValueNoise(x * 1.1f, z * 1.1f, p.seed + 17) * 0.4f;
				const float heightScale = (1.0f + p.bladeHeightJitter * (r0 * 2.0f - 1.0f)) * (0.72f + patch * 0.46f);
				b.height = (std::max)(0.02f, p.bladeHeight * heightScale);
				// 横の倍率（モデルの葉の幅 kTemplateBladeWidth を「葉の幅」にそろえる）。草むらの広がりも同じ割合で変わる。
				b.width = (std::max)(0.05f, p.bladeWidth / kTemplateBladeWidth * (0.85f + r1 * 0.3f));
				b.variant = static_cast<uint32_t>(rng() & 0xFFFFu);

				const float facing = r2 * XM_2PI;
				b.sideX = std::cos(facing);
				b.sideZ = std::sin(facing);

				const float leanDir = r3 * XM_2PI;
				const float leanAngle = p.bladeLean * std::pow(r4, 0.7f);
				b.leanX = std::cos(leanDir) * leanAngle;
				b.leanZ = std::sin(leanDir) * leanAngle;

				const float bright = 1.0f + p.colorJitter * (r5 * 2.0f - 1.0f);
				const float hue = p.colorJitter * (r6 * 2.0f - 1.0f) + (patch - 0.5f) * p.colorJitter;
				b.tint = XMFLOAT3(
					(std::max)(0.0f, bright * (1.0f + hue * 0.6f)),
					(std::max)(0.0f, bright),
					(std::max)(0.0f, bright * (1.0f - hue * 0.4f)));

				const int chunkX = static_cast<int>(std::floor(x / kChunkSize));
				const int chunkZ = static_cast<int>(std::floor(z / kChunkSize));
				const int chunkY = static_cast<int>(std::floor(b.root.y / kChunkYBand));
				const uint64_t key =
					(static_cast<uint64_t>(static_cast<uint32_t>(chunkX) & 0x1FFFFFu) << 43) |
					(static_cast<uint64_t>(static_cast<uint32_t>(chunkZ) & 0x1FFFFFu) << 22) |
					(static_cast<uint64_t>(static_cast<uint32_t>(chunkY) & 0x3FFFFFu));
				auto found = rt.chunkLookup.find(key);
				int chunkIndex;
				if (found == rt.chunkLookup.end())
				{
					chunkIndex = static_cast<int>(rt.scanChunks.size());
					rt.chunkLookup.emplace(key, chunkIndex);
					rt.scanChunks.emplace_back();
				}
				else chunkIndex = found->second;
				rt.scanChunks[chunkIndex].push_back(b);
				++rt.scanBladeCount;
			}
		}

		void FinishScan(Runtime& rt)
		{
			Debug::Logger::Instance().Info("Grass",
				"cmp_GrassField scan: colliders %d/%d, base surfaces %d, cells hit %d, rejected inside %d / slope %d / moving %d / not base %d / ceiling %d, blade ray miss %d / rejected %d, blades %d",
				rt.builtPhysicsReady, rt.physicsTotal, static_cast<int>(rt.allowedSurfaces.size()), rt.diagCellsHit, rt.diagRejectInside, rt.diagRejectNormal, rt.diagRejectMoving,
				rt.diagRejectSurface, rt.diagRejectClearance, rt.diagBladeRayMiss, rt.diagBladeRejected, static_cast<int>(rt.scanBladeCount));
			rt.blades.clear();
			rt.blades.reserve(rt.scanBladeCount);
			rt.chunks.clear();
			rt.chunks.reserve(rt.scanChunks.size());
			for (size_t listIndex = 0; listIndex < rt.scanChunks.size(); ++listIndex)
			{
				auto& list = rt.scanChunks[listIndex];
				if (list.empty()) continue;
				// 区画の中の草むらをランダムな順に並べ替える。並び順がそのまま遠くの間引きのランクになるので、
				// 先頭から何個取っても区画全体に均等に散らばる（升目の順のままだと、先頭は区画の端の列だけになる）。
				{
					std::mt19937 shuffleRng(HashCell(static_cast<int>(listIndex), static_cast<int>(list.size()), 11, rt.params.seed));
					std::shuffle(list.begin(), list.end(), shuffleRng);
				}
				ChunkRt c;
				c.first = static_cast<uint32_t>(rt.blades.size());
				c.count = static_cast<uint32_t>(list.size());
				c.baseY = list[0].root.y;
				c.minX = c.maxX = list[0].root.x;
				c.minZ = c.maxZ = list[0].root.z;
				for (const Blade& b : list)
				{
					c.baseY = (std::min)(c.baseY, b.root.y);
					c.minX = (std::min)(c.minX, b.root.x); c.maxX = (std::max)(c.maxX, b.root.x);
					c.minZ = (std::min)(c.minZ, b.root.z); c.maxZ = (std::max)(c.maxZ, b.root.z);
				}
				float maxH = 0.0f;
				for (const Blade& b : list) maxH = (std::max)(maxH, b.root.y - c.baseY + b.height);
				c.maxLocalHeight = (std::max)(maxH, 0.02f);
				// 葉の幅と曲がった分だけ外へ広げておく（プレイヤーの近さ判定とバウンディング用）。
				const float pad = rt.params.bladeHeight * 1.6f + rt.params.bladeWidth / kTemplateBladeWidth * 0.1f;
				c.minX -= pad; c.maxX += pad; c.minZ -= pad; c.maxZ += pad;
				rt.blades.insert(rt.blades.end(), list.begin(), list.end());
				rt.maxBladesPerChunk = (std::max)(rt.maxBladesPerChunk, c.count);
				rt.chunks.push_back(std::move(c));
			}
			rt.scanChunks.clear();
			rt.scanChunks.shrink_to_fit();
			rt.chunkLookup.clear();
			rt.scanBladeCount = 0;
			rt.meshCursor = 0;
			rt.phase = rt.chunks.empty() ? Phase::Ready : Phase::Meshing;
			if (rt.chunks.empty()) rt.retryAt = m_realTime + kEmptyRetrySeconds;
			else SaveCache(rt); // 空の結果は残さない（物理が間に合わなかっただけかもしれない）
		}

		// 区画の頂点を作る（草むらはランク順＝区画内の並び順。インデックスも同じ順に並ぶので、先頭から N 個の草むらは
		// インデックスの先頭の連続した範囲になる）。lodIndexCounts を渡すと、各 LOD 段で描くインデックス数を返す。
		void BuildChunkVertices(const Runtime& rt, const ChunkRt& chunk, bool bent,
			std::vector<SimpleVertex>& verts, std::vector<uint32_t>* indices,
			std::array<uint32_t, kLodLevels>* lodIndexCounts = nullptr, const float* meshBaseY = nullptr) const
		{
			// meshBaseY: 頂点の高さの基準（まとめのメッシュでは、まとめの一番低い区画の baseY）。
			const float baseY = meshBaseY ? *meshBaseY : chunk.baseY;
			size_t vertCount = 0, indexCount = 0;
			for (uint32_t i = 0; i < chunk.count; ++i)
			{
				const ClumpTemplate& tpl = TemplateOf(rt.blades[chunk.first + i]);
				vertCount += tpl.verts.size();
				indexCount += tpl.indices.size();
			}
			verts.resize(vertCount + 2);
			if (indices) { indices->clear(); indices->reserve(indexCount); }
			std::array<uint32_t, kLodLevels> lodClumps{};
			for (int level = 0; level < kLodLevels; ++level)
				lodClumps[level] = (std::max)(1u, (chunk.count + (1u << level) - 1u) >> level); // ceil(count / 2^level)
			if (lodIndexCounts) lodIndexCounts->fill(0);
			const XMFLOAT2 zero(0.0f, 0.0f);
			size_t cursor = 0;
			for (uint32_t i = 0; i < chunk.count; ++i)
			{
				const Blade& b = rt.blades[chunk.first + i];
				const ClumpTemplate& tpl = TemplateOf(b);
				const XMFLOAT2& bend = (bent && i < chunk.bend.size()) ? chunk.bend[i] : zero;
				BuildClumpVertices(b, tpl, baseY, bend, ClumpRank(i, chunk.count), rt.rootColor, rt.tipColor, &verts[cursor]);
				if (indices) AppendClumpIndices(*indices, tpl, static_cast<uint32_t>(cursor));
				cursor += tpl.verts.size();
				if (indices && lodIndexCounts)
				{
					for (int level = 0; level < kLodLevels; ++level)
						if (i + 1 == lodClumps[level]) (*lodIndexCounts)[level] = static_cast<uint32_t>(indices->size());
				}
			}
			// どの三角形からも使わない頂点を2つ置き、バウンディングを固定する。
			// 風の根元マスクはメッシュの高さ範囲から作られるので、倒れた草で範囲が縮むと
			// 残りの草の揺れ方まで変わってしまう。動的メッシュと静的メッシュでそろえるためでもある。
			verts[cursor + 0] = MakeBoundsVertex(XMFLOAT3(chunk.minX, 0.0f, chunk.minZ));
			verts[cursor + 1] = MakeBoundsVertex(XMFLOAT3(chunk.maxX, chunk.maxLocalHeight, chunk.maxZ));
		}

		// 静的な草のメッシュを作る。Polygon3D::CreateCustomMesh は Meshlet の階層（Mesh Shader 用のLOD）まで作るため、
		// 区画が数百あると読み込みに数秒かかっていた。草の区画は小さく、Mesh Shader の対象にならず
		// 普通のインデックス描画で描かれるので、Meshlet は作らない。
		// （Polygon3D::CreateCustomMeshNoMeshlets で、捨てる仮バッファを作らずに直接作る）
		static std::shared_ptr<Polygon3D> MakeStaticMesh(const std::vector<SimpleVertex>& verts, const std::vector<uint32_t>& indices)
		{
			if (verts.empty() || indices.empty()) return nullptr;
			auto poly = std::make_shared<Polygon3D>();
			if (!poly->CreateCustomMeshNoMeshlets(verts, indices)) return nullptr;
			Mesh* mesh = const_cast<Mesh*>(poly->GetMesh());
			if (!mesh) return nullptr;
			// CPU 側の写しは使わない（境界は AABB として残る）。草全体で数十〜数百MBになるので捨てる。
			mesh->ReleaseCpuGeometry();
			return poly;
		}

		// base と頂点/インデックスバッファを共有し、インデックスの firstIndex 番目から indexCount 個だけを描くメッシュ（LOD の段）。
		static std::shared_ptr<Polygon3D> MakeIndexRangeView(const Polygon3D& base, uint32_t firstIndex, uint32_t indexCount)
		{
			if (indexCount == 0) return nullptr;
			// 以前は「独自メッシュあり」にするためだけに捨てる Upload バッファを2本作っていて、
			// ビューが数百個あるステージでは読み込み（リトライ）のたびに 0.4 秒ほど止まっていた。
			auto poly = std::make_shared<Polygon3D>();
			if (!poly->CreateCustomMeshIndexRangeView(base, firstIndex, indexCount)) return nullptr;
			return poly;
		}

		// 区画を kGroupSize 四方ごとにまとめる（StepMeshing の最初に1回）。
		void BuildGroups(Runtime& rt)
		{
			rt.groups.clear();
			std::unordered_map<uint64_t, int> lookup;
			for (int ci = 0; ci < static_cast<int>(rt.chunks.size()); ++ci)
			{
				ChunkRt& c = rt.chunks[ci];
				const float cx = (c.minX + c.maxX) * 0.5f - rt.center.x;
				const float cz = (c.minZ + c.maxZ) * 0.5f - rt.center.z;
				const int64_t gx = static_cast<int64_t>(std::floor(cx / kGroupSize));
				const int64_t gz = static_cast<int64_t>(std::floor(cz / kGroupSize));
				const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(gx)) << 32) | static_cast<uint32_t>(gz);
				auto [it, inserted] = lookup.try_emplace(key, static_cast<int>(rt.groups.size()));
				if (inserted) rt.groups.emplace_back();
				GroupRt& g = rt.groups[it->second];
				const float top = c.baseY + c.maxLocalHeight;
				if (g.chunks.empty())
				{
					g.baseY = c.baseY; g.minX = c.minX; g.maxX = c.maxX; g.minZ = c.minZ; g.maxZ = c.maxZ; g.maxLocalHeight = top;
				}
				else
				{
					g.baseY = (std::min)(g.baseY, c.baseY);
					g.minX = (std::min)(g.minX, c.minX); g.maxX = (std::max)(g.maxX, c.maxX);
					g.minZ = (std::min)(g.minZ, c.minZ); g.maxZ = (std::max)(g.maxZ, c.maxZ);
					g.maxLocalHeight = (std::max)(g.maxLocalHeight, top); // いったん絶対の高さで持ち、最後に baseY を引く
				}
				g.chunks.push_back(ci);
				c.group = it->second;
			}
			for (GroupRt& g : rt.groups) g.maxLocalHeight -= g.baseY;
		}

		void StepMeshing(Runtime& rt, int budget)
		{
			std::vector<SimpleVertex> chunkVerts;
			std::vector<uint32_t> chunkIndices;
			std::vector<SimpleVertex> verts;
			std::vector<uint32_t> rankIndices, chunkSection, indices;
			struct ClumpRange { float rank; uint32_t begin, end; };
			std::vector<ClumpRange> clumps;
			struct ChunkRange { int chunk; uint32_t first; std::array<uint32_t, kLodLevels> lodCounts; };
			std::vector<ChunkRange> chunkRanges;
			int built = 0;
			if (rt.meshCursor == 0)
			{
				// 揺れの基準の高さ（草むらの一番高いくらい）。以前は区画の高さ範囲（根元の高さのばらつき込み）を使っていた。
				float maxHeight = 0.0f;
				for (const Blade& b : rt.blades) maxHeight = (std::max)(maxHeight, b.height);
				rt.invWindHeight = 1.0f / (std::max)(maxHeight + 0.1f, 0.05f);
				BuildGroups(rt);
			}
			// GPUへの転送は1本のコマンドリストにまとめ、最後に1回だけ待つ。
			Dx12Device::Instance().BeginUploadBatch();
			while (rt.meshCursor < static_cast<int>(rt.groups.size()) && built < budget)
			{
				GroupRt& group = rt.groups[rt.meshCursor++];
				verts.clear();
				chunkSection.clear();
				clumps.clear();
				chunkRanges.clear();
				for (int ci : group.chunks)
				{
					ChunkRt& chunk = rt.chunks[ci];
					std::array<uint32_t, kLodLevels> lodIndexCounts{};
					BuildChunkVertices(rt, chunk, false, chunkVerts, &chunkIndices, &lodIndexCounts, &group.baseY);
					// 動的メッシュ（区画1つ分）のバッファの大きさ。区画単体で作った時と同じ数（境界用の頂点2つ込み）。
					rt.maxChunkVerts = (std::max)(rt.maxChunkVerts, chunkVerts.size());
					rt.maxChunkIndices = (std::max)(rt.maxChunkIndices, chunkIndices.size());
					chunk.lod.fill(nullptr);
					if (chunkIndices.empty()) continue;

					// 区画の頂点（末尾の境界用の2つは除く。まとめ全体の境界を最後に足す）をまとめへ足す。
					const uint32_t vbase = static_cast<uint32_t>(verts.size());
					verts.insert(verts.end(), chunkVerts.begin(), chunkVerts.end() - 2);
					ChunkRange range{ ci, static_cast<uint32_t>(chunkSection.size()), lodIndexCounts };
					for (uint32_t idx : chunkIndices) chunkSection.push_back(idx + vbase);
					chunkRanges.push_back(range);

					// 草むらごとのインデックスの範囲（ランク順に並べ直す用）。
					uint32_t cursor = range.first;
					for (uint32_t i = 0; i < chunk.count; ++i)
					{
						const uint32_t n = static_cast<uint32_t>(TemplateOf(rt.blades[chunk.first + i]).indices.size());
						clumps.push_back({ ClumpRank(i, chunk.count), cursor, cursor + n });
						cursor += n;
					}
				}
				group.lod.fill(nullptr);
				if (verts.empty() || chunkSection.empty()) { ++built; continue; }
				verts.push_back(MakeBoundsVertex(XMFLOAT3(group.minX, 0.0f, group.minZ)));
				verts.push_back(MakeBoundsVertex(XMFLOAT3(group.maxX, group.maxLocalHeight, group.maxZ)));

				// 前半：まとめ全体をランク順に。段 k には「ランク < 1/2^k」の草むらがすべて入る
				// （区画ごとの段と同じ条件。シェーダーが残す草むらは必ず含まれる）。
				std::stable_sort(clumps.begin(), clumps.end(), [](const ClumpRange& a, const ClumpRange& b) { return a.rank < b.rank; });
				rankIndices.clear();
				rankIndices.reserve(chunkSection.size());
				std::array<uint32_t, kLodLevels> groupLodCounts{};
				int nextLevel = kLodLevels - 1;
				for (const ClumpRange& c : clumps)
				{
					// この草むらを足す前に、これより小さいランクで閉じる段を確定する（段 k の上限は 1/2^k）。
					while (nextLevel > 0 && c.rank >= 1.0f / static_cast<float>(1 << nextLevel))
					{
						groupLodCounts[nextLevel] = static_cast<uint32_t>(rankIndices.size());
						--nextLevel;
					}
					rankIndices.insert(rankIndices.end(), chunkSection.begin() + c.begin, chunkSection.begin() + c.end);
				}
				while (nextLevel > 0) { groupLodCounts[nextLevel] = static_cast<uint32_t>(rankIndices.size()); --nextLevel; }
				groupLodCounts[0] = static_cast<uint32_t>(rankIndices.size());

				const uint32_t chunkSectionStart = static_cast<uint32_t>(rankIndices.size());
				indices.clear();
				indices.reserve(rankIndices.size() + chunkSection.size());
				indices.insert(indices.end(), rankIndices.begin(), rankIndices.end());
				indices.insert(indices.end(), chunkSection.begin(), chunkSection.end());
				group.mesh = MakeStaticMesh(verts, indices);
				if (!group.mesh) { ++built; continue; }

				// 遠く用の段：同じバッファのインデックスの範囲だけを描くビュー（頂点のコピーは作らない）。
				// 間引いた分の太らせ方と、境目のなめらかな縮め方は頂点シェーダーが距離から決める。
				for (int level = 0; level < kLodLevels; ++level)
				{
					const uint32_t count = groupLodCounts[level];
					if (count == 0 || (level > 0 && count >= groupLodCounts[level - 1])) break; // これ以上減らない
					group.lod[level] = MakeIndexRangeView(*group.mesh, 0, count);
					if (!group.lod[level]) break;
				}
				for (const ChunkRange& r : chunkRanges)
				{
					ChunkRt& chunk = rt.chunks[r.chunk];
					for (int level = 0; level < kLodLevels; ++level)
					{
						const uint32_t count = r.lodCounts[level];
						if (count == 0 || (level > 0 && count >= r.lodCounts[level - 1])) break; // 草むらが少なく、これ以上減らない
						chunk.lod[level] = MakeIndexRangeView(*group.mesh, chunkSectionStart + r.first, count);
						if (!chunk.lod[level]) break;
					}
				}
				++built;
			}
			Dx12Device::Instance().EndUploadBatchAndWait();
			if (rt.meshCursor >= static_cast<int>(rt.groups.size()))
			{
				rt.phase = Phase::Ready;
				StoreBuiltCache(rt);
				Debug::Logger::Instance().Info("Grass", "cmp_GrassField: %d clumps / %d chunks / %d draw groups (%s)",
					static_cast<int>(rt.blades.size()), static_cast<int>(rt.chunks.size()), static_cast<int>(rt.groups.size()), rt.fromCache ? "cache" : "scanned");
			}
		}

		// ---------------------------------------------------------------
		// 風（頂点シェーダーへ渡す値）
		// ---------------------------------------------------------------
		void UpdateWind(const cmp_GrassField& field, Runtime& rt, float dt)
		{
			float target = 1.0f;
			if (field.timeReact)
			{
				if (GamePauseState::IsTimeRewinding()) target = -1.5f;
				else if (GamePauseState::IsTimeFastForwarding()) target = 2.5f;
				else if (GamePauseState::IsTimePaused()) target = 0.0f;
			}
			rt.timeScale += (target - rt.timeScale) * (std::min)(1.0f, dt * 5.0f);

			float dirRad = field.windDirectionDeg * (XM_PI / 180.0f);
			float dirX = std::cos(dirRad), dirZ = std::sin(dirRad);
			float gust = 0.0f, speedScale = 1.0f;
			if (field.reactToGlobalWind)
			{
				gust = std::clamp(cmp_DeformableModelRenderer::GetGlobalWind01(), 0.0f, 8.0f);
				if (gust > 0.0f)
				{
					const auto& g = cmp_DeformableModelRenderer::GlobalWind();
					const float mix = std::clamp(gust * 0.6f, 0.0f, 1.0f);
					dirX = dirX * (1.0f - mix) + g.directionX * mix;
					dirZ = dirZ * (1.0f - mix) + g.directionZ * mix;
					const float len = std::sqrt(dirX * dirX + dirZ * dirZ);
					if (len > 1.0e-5f) { dirX /= len; dirZ /= len; } else { dirX = 1.0f; dirZ = 0.0f; }
					speedScale = std::clamp(g.speedScale, 0.0f, 8.0f);
				}
			}
			// 風向きの急な切り替わり（全体の風の出入り）で草が跳ねないよう、向きはなめらかに追いかける。
			if (!rt.windDirInit) { rt.windDirX = dirX; rt.windDirZ = dirZ; rt.windDirInit = true; }
			const float follow = (std::min)(1.0f, dt * 1.5f);
			rt.windDirX += (dirX - rt.windDirX) * follow;
			rt.windDirZ += (dirZ - rt.windDirZ) * follow;
			{
				const float len = std::sqrt(rt.windDirX * rt.windDirX + rt.windDirZ * rt.windDirZ);
				if (len > 1.0e-5f) { rt.windDirX /= len; rt.windDirZ /= len; } else { rt.windDirX = 1.0f; rt.windDirZ = 0.0f; }
			}

			// 時間は「速さ × 時間」を積み上げた位相で渡す。速さが変わっても揺れの位相が飛ばない。
			const float speedNow = (std::max)(field.windSpeed, 0.0f) * (1.0f + gust * 0.4f) * speedScale;
			rt.prevWindTime = rt.windTime;
			rt.windTime += dt * rt.timeScale * speedNow;
			// 長時間でも sin の精度が落ちないよう、たまに巻き戻す（周期の整数倍ではないが一瞬なので目立たない）。
			if (std::fabs(rt.windTime) > 20000.0f) { rt.windTime = 0.0f; rt.prevWindTime = 0.0f; }

			// 振幅は「先端がどれだけ横へずれるか」の基準（m）。草むらの高さに比例させ、75cmの草で先が16cmほど。
			// 突風の帯が来た所はさらに大きくなびく（シェーダー側）。
			const float strength = std::clamp(field.windStrength, 0.0f, 10.0f);
			const float amplitude = strength * (std::max)(field.bladeHeight, 0.02f) * 0.22f * (1.0f + gust * 1.1f);
			rt.deform0 = XMFLOAT4(amplitude > 0.0f ? 1.0f : 0.0f, static_cast<float>(kWindMode), amplitude, (std::max)(field.windWaveScale, 0.01f));
			// w = 1 / 揺れの基準の高さ（株ごとの根元から測る。inc_ShaderHeader.hlsli の ApplyMeshDeformPositionWithClump）。
			rt.deform1 = XMFLOAT4(1.0f, rt.windTime, rt.prevWindTime, rt.invWindHeight);
			rt.deform2 = XMFLOAT4(rt.windDirX, 1.0f, rt.windDirZ, kCameraFadeRadius);
			// x,y は根元マスク用（0 = 根元は動かさない）。z = 突風の帯の強さ、w = いつも少し風下へなびく量（直立を保つため小さめ）。
			rt.deform4 = XMFLOAT4(0.0f, 0.0f, std::clamp(field.windGust, 0.0f, 4.0f) * (1.0f + gust * 0.5f), 0.12f + gust * 0.25f);
		}

		// ---------------------------------------------------------------
		// プレイヤーに押される草（近くの区画だけCPUで曲げ直す）
		// ---------------------------------------------------------------
		// 区画 ci を動的にする。空いている枠が無ければ作る。曲がっていない頂点とインデックスはここで一度だけ作る。
		int AcquireSlot(Runtime& rt, int ci)
		{
			int index = -1;
			for (int i = 0; i < static_cast<int>(rt.slots.size()); ++i)
				if (rt.slots[i].chunk < 0) { index = i; break; }
			if (index < 0)
			{
				if (static_cast<int>(rt.slots.size()) >= kMaxDynamicChunks) return -1;
				SlotRt slot;
				const size_t maxV = (std::max)(rt.maxChunkVerts, static_cast<size_t>(3));
				const size_t maxI = (std::max)(rt.maxChunkIndices, static_cast<size_t>(3));
				for (auto& b : slot.buffers)
				{
					b = std::make_shared<Polygon3D>();
					if (!b->CreateDynamicCustomMesh(maxV, maxI))
					{
						for (auto& r : slot.buffers) DeferReleasePolygon(r);
						return -1;
					}
				}
				slot.indexChunk.fill(-1);
				slot.lastDrawnFrame.fill(0);
				rt.slots.push_back(std::move(slot));
				index = static_cast<int>(rt.slots.size()) - 1;
			}

			SlotRt& slot = rt.slots[index];
			ChunkRt& c = rt.chunks[ci];
			// 以前に同じ区画を受け持っていたバッファも中身は古いので、どのバッファにも一度は全部を送り直す。
			slot.indexChunk.fill(-1);
			BuildChunkVertices(rt, c, false, slot.baseVerts, &slot.indices);
			slot.workVerts = slot.baseVerts;
			slot.clumpFirstVert.resize(c.count);
			uint32_t cursor = 0;
			for (uint32_t i = 0; i < c.count; ++i)
			{
				slot.clumpFirstVert[i] = cursor;
				cursor += static_cast<uint32_t>(TemplateOf(rt.blades[c.first + i]).verts.size());
			}
			slot.clumpBent.assign(c.count, 0);
			slot.clumpHasOffset.assign(c.count, 0);
			slot.clumpPending.assign(c.count, 0);
			slot.pendingList.clear();
			slot.chunk = ci;
			slot.uploaded = false;
			slot.dirty = true;
			c.slot = index;
			c.bend.assign(c.count, XMFLOAT2(0.0f, 0.0f));
			c.bendVel.assign(c.count, XMFLOAT2(0.0f, 0.0f));
			c.trail.assign(c.count, XMFLOAT2(0.0f, 0.0f));
			return index;
		}

		void ReleaseSlot(Runtime& rt, ChunkRt& chunk)
		{
			if (chunk.slot >= 0 && chunk.slot < static_cast<int>(rt.slots.size()))
			{
				SlotRt& slot = rt.slots[chunk.slot];
				slot.chunk = -1;
				slot.uploaded = false;
			}
			chunk.slot = -1;
			chunk.bend.clear(); chunk.bend.shrink_to_fit();
			chunk.bendVel.clear(); chunk.bendVel.shrink_to_fit();
			chunk.trail.clear(); chunk.trail.shrink_to_fit();
		}

		// 草むら i の頂点を書き換えた。まだ送っていない印を全バッファぶん付ける。
		static void MarkClumpPending(SlotRt& slot, uint32_t i)
		{
			constexpr uint8_t kAll = static_cast<uint8_t>((1u << kDynamicBufferCount) - 1u);
			if (slot.clumpPending[i] == 0) slot.pendingList.push_back(i);
			slot.clumpPending[i] = kAll;
		}

		// 動的メッシュへ書く。GPUがまだ読んでいるかもしれないバッファを上書きしないよう、書くたびに次のバッファへ進む
		// （4つを順に使うので、同じバッファへ書くのは少なくとも4フレーム後）。インデックスは区画が変わった時だけ送る。
		// 同じ区画を受け持ったままのバッファには、そのバッファへ最後に書いてから変わった草むらの頂点だけを送る。
		bool UploadSlot(const Runtime& rt, SlotRt& slot) const
		{
			// 最後に描いてから kDynamicBufferCount フレーム以上たったバッファだけに書く（GPUが読み終わっている）。
			int next = -1;
			for (int k = 1; k <= kDynamicBufferCount; ++k)
			{
				const int b = (slot.current + k) % kDynamicBufferCount;
				if (slot.uploaded && b == slot.current) continue;
				if (m_frame >= slot.lastDrawnFrame[b] + kDynamicBufferCount) { next = b; break; }
			}
			if (next < 0) return false; // 空きが無い。次のフレームに送る
			auto& buffer = slot.buffers[next];
			if (!buffer) return false;
			const uint8_t bit = static_cast<uint8_t>(1u << next);
			bool ok = false;
			if (slot.indexChunk[next] != slot.chunk)
			{
				// 区画が変わった（または初めて書く）バッファには全部を送る。
				ok = buffer->UpdateDynamicCustomMesh(slot.workVerts, slot.indices);
				if (ok)
				{
					slot.indexChunk[next] = slot.chunk;
					for (uint32_t i : slot.pendingList) slot.clumpPending[i] &= static_cast<uint8_t>(~bit);
				}
			}
			else
			{
				// 変わった草むらの頂点だけを、Upload ヒープのバッファへ直接書く。
				const Mesh* mesh = buffer->GetMesh();
				ID3D12Resource* vb = mesh ? mesh->GetVertexResource() : nullptr;
				void* mapped = nullptr;
				const D3D12_RANGE noRead{ 0, 0 };
				if (vb && SUCCEEDED(vb->Map(0, &noRead, &mapped)) && mapped)
				{
					auto* dst = static_cast<SimpleVertex*>(mapped);
					const ChunkRt& c = rt.chunks[slot.chunk];
					for (uint32_t i : slot.pendingList)
					{
						if ((slot.clumpPending[i] & bit) == 0) continue;
						const size_t first = slot.clumpFirstVert[i];
						const size_t n = TemplateOf(rt.blades[c.first + i]).verts.size();
						std::memcpy(dst + first, slot.workVerts.data() + first, n * sizeof(SimpleVertex));
						slot.clumpPending[i] &= static_cast<uint8_t>(~bit);
					}
					vb->Unmap(0, nullptr);
					ok = true;
				}
			}
			if (ok)
			{
				slot.current = next;
				slot.uploaded = true;
				// 全バッファへ送り終えた草むらを一覧から外す。
				slot.pendingList.erase(std::remove_if(slot.pendingList.begin(), slot.pendingList.end(),
					[&](uint32_t i) { return slot.clumpPending[i] == 0; }), slot.pendingList.end());
			}
			else slot.indexChunk[next] = -1;
			return ok;
		}

		void UpdatePlayer(const cmp_GrassField& field, Runtime& rt, bool hasPlayer, const XMFLOAT3& playerPos, float dt)
		{
			if (rt.phase != Phase::Ready || rt.chunks.empty()) return;

			// プレイヤーの速さ（1フレームの差は揺れるので少しならす）。
			bool interact = hasPlayer && field.playerInteraction;
			if (interact)
			{
				if (rt.hasPrevPlayer && dt > 1.0e-5f)
				{
					const float dx = playerPos.x - rt.playerPos.x;
					const float dz = playerPos.z - rt.playerPos.z;
					const float dy = playerPos.y - rt.playerPos.y;
					if (dx * dx + dy * dy + dz * dz > kTeleportDistance * kTeleportDistance)
					{
						rt.playerVel = XMFLOAT2(0.0f, 0.0f);
					}
					else
					{
						const float a = (std::min)(1.0f, dt * 14.0f);
						rt.playerVel.x += (dx / dt - rt.playerVel.x) * a;
						rt.playerVel.y += (dz / dt - rt.playerVel.y) * a;
					}
				}
				rt.playerPos = playerPos;
				rt.hasPrevPlayer = true;
			}
			else
			{
				rt.hasPrevPlayer = false;
				rt.playerVel = XMFLOAT2(0.0f, 0.0f);
			}

			const float radius = (std::max)(field.interactionRadius, 0.05f);
			// 押しのける範囲の外側にも、走っている間だけ草がざわっと揺れる輪を作る。
			const float outer = radius * 1.7f;
			const XMFLOAT3 P = rt.playerPos;
			const float playerSpeed = std::sqrt(rt.playerVel.x * rt.playerVel.x + rt.playerVel.y * rt.playerVel.y);
			const float rustle = std::clamp((playerSpeed - 0.4f) / 5.0f, 0.0f, 1.0f);

			// 近づいた区画を動的にする。
			if (interact)
			{
				for (int ci = 0; ci < static_cast<int>(rt.chunks.size()); ++ci)
				{
					ChunkRt& c = rt.chunks[ci];
					if (c.slot >= 0) continue;
					if (P.x < c.minX - outer || P.x > c.maxX + outer || P.z < c.minZ - outer || P.z > c.maxZ + outer) continue;
					if (P.y < c.baseY - 0.6f || P.y > c.baseY + c.maxLocalHeight + 1.4f) continue;
					if (AcquireSlot(rt, ci) < 0) break;
				}
			}

			const float push = std::clamp(field.pushStrength, 0.0f, 5.0f);
			const float drag = std::clamp(field.dragStrength, 0.0f, 5.0f);
			const float rec = std::clamp(field.recoverSpeed, 0.1f, 5.0f);
			// 押されている間は素早く倒れる。離れたら「踏み跡」を目標にして少し揺れ戻り、
			// 踏み跡そのものが数秒かけて消えていくので、通った所がしばらく倒れたまま残る。
			const float kPush = 220.0f, cPush = 26.0f;
			const float kRecover = 26.0f * rec * rec, cRecover = 4.0f * rec;
			const float trailKeep = 0.8f;                                       // 押された角度の何割を跡として残すか
			const float trailDecay = std::exp(-dt * rec / kTrailSeconds);       // 跡が消えていく速さ
			const int substeps = std::clamp(static_cast<int>(std::ceil(dt / (1.0f / 120.0f))), 1, 4);
			const float h = dt / static_cast<float>(substeps);

			// 動的な区画を集める。区画ごとの計算（ばね・頂点の作り直し）は互いに独立なのでジョブで並列に回し、
			// GPU バッファへの書き込みと枠の解放だけを後でメインスレッドが順に行う。
			m_activeChunks.clear();
			for (int ci = 0; ci < static_cast<int>(rt.chunks.size()); ++ci)
				if (rt.chunks[ci].slot >= 0) m_activeChunks.push_back({ ci, false, false });
			if (m_activeChunks.empty()) return;

			auto simulateChunk = [&](ActiveChunk& job)
			{
				ChunkRt& c = rt.chunks[job.chunk];
				SlotRt& slot = rt.slots[c.slot];

				const bool isNear = interact &&
					P.x >= c.minX - outer && P.x <= c.maxX + outer && P.z >= c.minZ - outer && P.z <= c.maxZ + outer &&
					P.y >= c.baseY - 0.6f && P.y <= c.baseY + c.maxLocalHeight + 1.4f;

				float motion = 0.0f;
				bool changed = !slot.uploaded;
				if (dt > 0.0f)
				{
					for (uint32_t i = 0; i < c.count; ++i)
					{
						const Blade& b = rt.blades[c.first + i];
						XMFLOAT2 target(0.0f, 0.0f);
						if (isNear)
						{
							const float dx = b.root.x - P.x;
							const float dz = b.root.z - P.z;
							const float d2 = dx * dx + dz * dz;
							if (d2 < outer * outer)
							{
								const float d = std::sqrt(d2);
								// 内側は押しのけて倒す。外側の輪は走っている時だけ浅く揺らす。
								const float f = d < radius
									? SmoothStep01(1.0f - d / radius) * 0.8f + 0.2f
									: SmoothStep01(1.0f - (d - radius) / (outer - radius)) * 0.2f * rustle;
								// 足元より下の草には効かせない。跳んで草の先より上へ行けば効かなくなる（長い草ほど高くまで当たる）。
								const float above = P.y - b.root.y;
								const float full = (std::max)(0.5f, b.height * 0.6f);
								const float none = b.height + 0.35f;
								float hw = 0.0f;
								if (above >= -0.4f && above <= full) hw = 1.0f;
								else if (above > full && above < none) hw = 1.0f - (above - full) / (none - full);
								const float w = f * hw;
								if (w > 0.0f)
								{
									float ax = b.sideX, az = b.sideZ;
									if (d > 1.0e-4f) { ax = dx / d; az = dz / d; }
									// 外へ押しのける分 + 走った向きへ引きずられる分。
									target.x = ax * 1.35f * push * w + rt.playerVel.x * 0.13f * drag * w;
									target.y = az * 1.35f * push * w + rt.playerVel.y * 0.13f * drag * w;
									const float tl = std::sqrt(target.x * target.x + target.y * target.y);
									if (tl > kMaxBendAngle) { target.x *= kMaxBendAngle / tl; target.y *= kMaxBendAngle / tl; }
								}
							}
						}

						// 踏み跡：強く押された時の倒れ方を覚えておき、ゆっくり消していく。
						XMFLOAT2& tr = c.trail[i];
						tr.x *= trailDecay; tr.y *= trailDecay;
						if (tr.x * tr.x + tr.y * tr.y < 0.03f * 0.03f) tr = XMFLOAT2(0.0f, 0.0f); // ほぼ消えたら終わり（区画を早く静的へ戻す）
						const float tgtLen = std::sqrt(target.x * target.x + target.y * target.y);
						const float trLen = std::sqrt(tr.x * tr.x + tr.y * tr.y);
						if (tgtLen * trailKeep > trLen) { tr.x = target.x * trailKeep; tr.y = target.y * trailKeep; }
						const XMFLOAT2 goal = tgtLen > trLen ? target : tr;

						XMFLOAT2& cur = c.bend[i];
						XMFLOAT2& vel = c.bendVel[i];
						const XMFLOAT2 before = cur;
						const float curLen = std::sqrt(cur.x * cur.x + cur.y * cur.y);
						const float goalLen = std::sqrt(goal.x * goal.x + goal.y * goal.y);
						const bool pushing = tgtLen > 0.0f && goalLen > curLen + 0.02f;
						const float k = pushing ? kPush : kRecover;
						const float cdamp = pushing ? cPush : cRecover;
						for (int s = 0; s < substeps; ++s)
						{
							vel.x += ((goal.x - cur.x) * k - vel.x * cdamp) * h;
							vel.y += ((goal.y - cur.y) * k - vel.y * cdamp) * h;
							cur.x += vel.x * h;
							cur.y += vel.y * h;
						}
						float l = std::sqrt(cur.x * cur.x + cur.y * cur.y);
						if (l > kMaxBendAngle) { cur.x *= kMaxBendAngle / l; cur.y *= kMaxBendAngle / l; l = kMaxBendAngle; }
						motion = (std::max)(motion, (std::max)(l + 0.1f * std::sqrt(vel.x * vel.x + vel.y * vel.y), trLen));

						// 頂点を作り直すのは、形が変わった草むらだけ。戻りきった草むらは曲がっていない頂点に戻す。
						// 作り直した頂点には「前のフレームの位置との差」を入れ、Velocity パスで踏まれた草の動きを
						// モーションベクトルに出す（無いと FSR3 / フレーム生成が倒れる前の位置を引きずって残像になる）。
						const bool bentNow = l > 1.0e-3f;
						const float moved = std::fabs(cur.x - before.x) + std::fabs(cur.y - before.y);
						if (bentNow && (moved > 1.0e-4f || !slot.clumpBent[i]))
						{
							const ClumpTemplate& tpl = TemplateOf(b);
							slot.scratch.resize(tpl.verts.size());
							BuildClumpVertices(b, tpl, c.baseY, cur, ClumpRank(i, c.count), rt.rootColor, rt.tipColor, slot.scratch.data());
							ReplaceClumpVertices(slot, i, slot.scratch.data(), tpl.verts.size());
							slot.clumpBent[i] = 1;
							changed = true;
						}
						else if (!bentNow && slot.clumpBent[i])
						{
							const size_t first = slot.clumpFirstVert[i];
							const size_t n = TemplateOf(b).verts.size();
							ReplaceClumpVertices(slot, i, slot.baseVerts.data() + first, n);
							slot.clumpBent[i] = 0;
							changed = true;
						}
						else if (slot.clumpHasOffset[i])
						{
							// このフレームは動かなかった。前のフレームとの差を 0 に戻す。
							ClearClumpOffset(rt, slot, c, i);
							changed = true;
						}
					}
				}
				else
				{
					// 止まっている間は形を保つ（解放もしない）。動いていないので、前のフレームとの差は 0 に戻す。
					motion = 1.0f;
					for (uint32_t i = 0; i < c.count; ++i)
					{
						if (!slot.clumpHasOffset[i]) continue;
						ClearClumpOffset(rt, slot, c, i);
						changed = true;
					}
				}

				// 起き上がり終わった区画は静的メッシュに戻す（静的メッシュは曲がり0なので切り替えても形は同じ）。
				job.release = !isNear && motion < kSettledMotion;
				job.changed = changed;
			};

			const uint32_t jobCount = static_cast<uint32_t>(m_activeChunks.size());
			if (jobCount >= 2)
			{
				JobSystem::Instance().ParallelFor(jobCount, 1, [&](uint32_t begin, uint32_t end)
					{
						for (uint32_t k = begin; k < end; ++k) simulateChunk(m_activeChunks[k]);
					});
			}
			else
			{
				simulateChunk(m_activeChunks[0]);
			}

			for (const ActiveChunk& job : m_activeChunks)
			{
				ChunkRt& c = rt.chunks[job.chunk];
				if (job.release) { ReleaseSlot(rt, c); continue; }
				// 形が変わらなかったフレームは送らず、前に送ったバッファをそのまま描く。
				SlotRt& slot = rt.slots[c.slot];
				slot.dirty = slot.dirty || job.changed;
				if (slot.dirty && UploadSlot(rt, slot)) slot.dirty = false;
			}
		}

		// 草むら i の頂点を src で置き換え、前のフレームの位置との差（Velocity パス用）を頂点に入れる。
		static void ReplaceClumpVertices(SlotRt& slot, uint32_t i, const SimpleVertex* src, size_t n)
		{
			SimpleVertex* dst = slot.workVerts.data() + slot.clumpFirstVert[i];
			for (size_t k = 0; k < n; ++k)
			{
				const XMFLOAT3 prev = dst[k].position;
				dst[k] = src[k];
				SetPrevFrameOffset(dst[k], prev.x - src[k].position.x, prev.y - src[k].position.y, prev.z - src[k].position.z);
			}
			slot.clumpHasOffset[i] = 1;
			MarkClumpPending(slot, i);
		}

		static void ClearClumpOffset(const Runtime& rt, SlotRt& slot, const ChunkRt& c, uint32_t i)
		{
			SimpleVertex* dst = slot.workVerts.data() + slot.clumpFirstVert[i];
			const size_t n = TemplateOf(rt.blades[c.first + i]).verts.size();
			for (size_t k = 0; k < n; ++k) dst[k].boneIndex = XMUINT4(0, 0, 0, 0);
			slot.clumpHasOffset[i] = 0;
			MarkClumpPending(slot, i);
		}

		std::unordered_map<uint64_t, Runtime> m_runtimes;
		struct DrawItem { float d2; int index; bool isGroup; }; // index: isGroup ならまとめ、でなければ区画
		std::vector<DrawItem> m_drawList;          // Draw の作業用（毎回の確保を避ける）
		struct ActiveChunk { int chunk; bool release; bool changed; };
		std::vector<ActiveChunk> m_activeChunks;   // UpdatePlayer の作業用（プレイヤーに押されて動いている区画）
		uint64_t m_frame = 0;
		float m_realTime = 0.0f;
	};
}

// =====================================================================
// 登録
// =====================================================================
namespace HRGen_cmp_GrassField
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_GrassField);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 269;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Effect;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_GrassField>(e); }

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_GrassField>(e)) w.Emplace<ECS::cmp_GrassField>(e);
	}

	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_GrassField>(e); }

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_GrassField>(e)) c->ExposeToEditor();
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_GrassField>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_GrassField>(e);
		if (!c) c = w.Emplace<ECS::cmp_GrassField>(e);
		if (c) c->LoadData(in);
	}

	static void InstallSystem(ECS::World& world) { world.AddSystem<ECS::sys_GrassField>(); }
}

void Register_cmp_GrassField(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_GrassField,
		HRGen_cmp_GrassField::kCategory,
		HRGen_cmp_GrassField::kOrder,
		&HRGen_cmp_GrassField::Has,
		&HRGen_cmp_GrassField::Add,
		&HRGen_cmp_GrassField::Remove,
		&HRGen_cmp_GrassField::Draw);

	bool systemRegistered = false;
	if (host.RegisterEcsInstaller)
	{
		// プレイヤーが動いた後で位置を読む（sys_GpuMoteField と同じく PreDraw で）。
		systemRegistered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GrassField, 1016, &HRGen_cmp_GrassField::InstallSystem);
	}

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_GrassField::kTypeKey,
		HRGen_cmp_GrassField::kOrder,
		ownerId,
		&HRGen_cmp_GrassField::Has,
		&HRGen_cmp_GrassField::Add,
		&HRGen_cmp_GrassField::Save,
		&HRGen_cmp_GrassField::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_GrassField::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_GrassField::kTypeKey);
		host.Log(message.c_str());
		if (systemRegistered) host.Log("Registered HotReload ECS system: sys_GrassField");
	}
}

bool GrassLoadState::IsLoading()
{
	return std::chrono::steady_clock::now() < g_grassLoadingUntil;
}
