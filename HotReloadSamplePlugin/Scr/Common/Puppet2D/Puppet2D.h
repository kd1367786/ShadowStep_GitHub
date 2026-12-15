#pragma once

#include "Pch.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class Texture;

// =====================================================================
// Puppet2D: Live2D と同じ考え方の 2D パペット。
//
// 1枚絵を部品（パーツ）に分け、パーツごとに格子状のメッシュを張る。
// 「パラメータ」（顔の向き・目の開き・口の開き…）の値に、パーツの位置・回転・拡大・
// 曲げ・不透明度を「キー」として結び付け、値に応じて補間して変形する。
// その上に、揺れもの（物理）・まばたき・呼吸・口パク・視線・表情・モーションを重ねる。
//
// データは JSON（*.puppet.json）。座標は「キャンバス」単位で、中心が原点・+Y が上。
// 描画は Puppet2DRenderer が行う。
// =====================================================================
namespace Puppet2D
{
	struct ParamDef
	{
		std::string id;
		float min = -1.0f;
		float max = 1.0f;
		float def = 0.0f;
	};

	// あるパラメータ値でのパーツの変形。キーの間は線形に補間する。
	// 位置・回転・傾き・曲げは足し合わせ、拡大と不透明度は掛け合わせる。
	struct KeyFrame
	{
		float x = 0.0f, y = 0.0f;   // 移動（キャンバス単位）
		float rot = 0.0f;           // 回転（度。反時計回りが正）
		float sx = 1.0f, sy = 1.0f; // 拡大（支点まわり）
		float opacity = 1.0f;
		float skewX = 0.0f;         // 上下の高さに比例して横へずらす（パーツの高さ1つぶんでこの量）
		float bendX = 0.0f;         // 支点から縦に離れるほど横へ曲げる（二乗。端でこの量）
		float bendY = 0.0f;         // 支点から横に離れるほど縦へ曲げる（二乗。端でこの量）
	};

	struct ParamKey
	{
		int param = -1;
		std::vector<float> values;     // 昇順
		std::vector<KeyFrame> frames;  // values と同じ数
	};

	struct PartDef
	{
		std::string id;
		std::string texture;  // 空なら描かない（変形だけを子へ伝える「まとめ役」）。同じ名前のパーツは1枚を共有する
		// テクスチャのどこを使うか（0..1、v は下向き）。アトラス（全パーツを詰めた1枚）なら、そのパーツの範囲。
		float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
		int parent = -1;
		int order = 0;        // 小さいほど奥
		float cx = 0.0f, cy = 0.0f, w = 0.0f, h = 0.0f; // 絵の置き場所（中心と大きさ）
		float px = 0.0f, py = 0.0f;                     // 支点
		int cols = 1, rows = 1;                         // メッシュの分割
		float opacity = 1.0f;
		std::vector<ParamKey> keys;
	};

	// 揺れもの。入力パラメータの重み付き和を、ばねで遅れて追いかけ、その遅れを出力へ書く。
	// 頭を右へ振ると、耳や羽は一瞬左へ取り残されてから揺り戻す。
	struct PhysicsDef
	{
		int output = -1;
		std::vector<std::pair<int, float>> inputs; // (param, weight)
		float stiffness = 60.0f;  // ばねの強さ
		float damping = 7.0f;     // 減衰
		float gain = 1.0f;        // 遅れ → 出力の倍率
	};

	struct MotionCurve
	{
		int param = -1;
		std::vector<std::pair<float, float>> points; // (秒, 値)。値は既定値からの足し算
	};

	struct MotionDef
	{
		std::string name;
		float duration = 1.0f;
		bool loop = false;
		float fade = 0.15f;
		std::vector<MotionCurve> curves;
	};

	struct ExpressionDef
	{
		std::string name;
		std::vector<std::pair<int, float>> values; // (param, 既定値からの足し算)
	};

	class Rig
	{
	public:
		bool Load(const std::string& jsonPathUtf8, std::string& outError);
		bool IsLoaded() const { return m_loaded; }

		int FindParam(std::string_view id) const;
		int FindPart(std::string_view id) const;
		const MotionDef* FindMotion(std::string_view name) const;
		const ExpressionDef* FindExpression(std::string_view name) const;

		// 描く順（order の小さい順）のパーツ番号。
		const std::vector<int>& DrawOrder() const { return m_drawOrder; }
		// 読み込んだテクスチャ（パーツ番号ごと。まとめ役は空）。
		const std::shared_ptr<Texture>& PartTexture(int part) const { return m_textures[static_cast<size_t>(part)]; }

		float canvasW = 512.0f;
		float canvasH = 512.0f;
		std::vector<ParamDef> params;
		std::vector<PartDef> parts;   // 親が子より先に並ぶ
		std::vector<PhysicsDef> physics;
		std::vector<MotionDef> motions;
		std::vector<ExpressionDef> expressions;

	private:
		bool m_loaded = false;
		std::vector<int> m_drawOrder;
		std::vector<std::shared_ptr<Texture>> m_textures;
	};

	// 変形後のメッシュ。座標はキャンバス単位。
	struct Vertex
	{
		float x, y;
		float u, v;
		float alpha;
	};

	struct DrawItem
	{
		int part = -1;
		uint32_t firstIndex = 0;
		uint32_t indexCount = 0;
	};

	class Pose
	{
	public:
		// パラメータ値でリグを変形し、描く頂点とパーツの並びを作る。
		void Evaluate(const Rig& rig, const std::vector<float>& values);

		std::vector<Vertex> vertices;
		std::vector<uint32_t> indices;
		std::vector<DrawItem> items; // 描く順。見えないパーツは入れない
	};

	// 動きの制御。毎フレーム Update を呼び、Values() を Pose へ渡す。
	class Controller
	{
	public:
		void Bind(const Rig& rig);
		bool IsBound() const { return m_rig != nullptr; }

		// 視線と顔の向き（-1..1。+X 右、+Y 上）。
		void SetLook(float x, float y) { m_lookX = x; m_lookY = y; }
		// しゃべっている間 true。口がぱくぱく動く。
		void SetTalking(bool talking) { m_talking = talking; }
		// 表情。名前の無い表情（"" など）で普通の顔へ戻る。
		void SetExpression(std::string_view name);
		const std::string& Expression() const { return m_expression; }
		// モーションを再生する。同じモーションが再生中なら restart で頭から。
		void PlayMotion(std::string_view name, bool restart = true);
		void StopMotion(std::string_view name);
		bool IsMotionPlaying(std::string_view name) const;
		// このフレームだけ足す値（呼んだ側が毎フレーム入れ直す）。
		void AddParam(int param, float value);
		void AddParam(std::string_view id, float value);

		void Update(float dt);
		const std::vector<float>& Values() const { return m_values; }

	private:
		struct ActiveMotion
		{
			const MotionDef* def = nullptr;
			float time = 0.0f;
			bool stopping = false;
			float stopTime = 0.0f;
		};
		struct PhysicsState
		{
			float x = 0.0f, v = 0.0f;
			bool init = false;
		};

		float SampleCurve(const MotionCurve& curve, float t) const;
		void ApplyBlink(float dt);

		const Rig* m_rig = nullptr;
		std::vector<float> m_values;
		std::vector<float> m_additive;
		std::vector<float> m_expressionValue;   // 表情の今の量（滑らかに追う）
		std::vector<float> m_expressionTarget;
		std::vector<ActiveMotion> m_motions;
		std::vector<PhysicsState> m_physics;
		std::string m_expression;

		float m_time = 0.0f;
		float m_lookX = 0.0f, m_lookY = 0.0f;
		float m_angleX = 0.0f, m_angleY = 0.0f;
		float m_eyeX = 0.0f, m_eyeY = 0.0f;
		bool m_talking = false;
		float m_mouth = 0.0f;
		float m_blinkTimer = 2.0f;
		float m_blinkPhase = -1.0f;  // <0 で開いている
		float m_blink = 1.0f;        // 1 で開いている
		uint32_t m_seed = 0x9E3779B9u;

		// よく使うパラメータの番号（無ければ -1）
		int m_pAngleX = -1, m_pAngleY = -1, m_pEyeBallX = -1, m_pEyeBallY = -1;
		int m_pEyeOpenL = -1, m_pEyeOpenR = -1, m_pMouthOpen = -1, m_pBreath = -1;
	};
}
