#pragma once

#include <DirectXMath.h>
#include <vector>

// sys_MoverMotiveFx（歯車・送風機の部品を動かす）から sys_GimmickFx（火花・風の帯などのエフェクト）へ、
// その時の部品の様子を渡す。
//
// sys_MoverMotiveFx が PreUpdate で毎フレーム積み直し、sys_GimmickFx が PreDraw で読む。
// 見た目だけの受け渡しなので、ゲームの判定には使わない。
// 同じプラグインDLLの中だけで使う（inline 関数の static は DLL ごとに1つ）。
namespace MoverMotiveFxShared
{
	// 歯車1枚。
	struct Gear
	{
		DirectX::XMFLOAT3 center{};   // ワールド位置
		DirectX::XMFLOAT3 axis{ 0.0f, 1.0f, 0.0f }; // 回転軸（単位ベクトル）
		float radius = 1.0f;          // 外周の半径（m）
		float angle = 0.0f;           // 今の回転角（ラジアン）
		float angularSpeed = 0.0f;    // 回転の速さ（ラジアン/秒。符号は axis まわり）
		bool pinion = false;          // 大きな歯車に噛み合う小さな歯車か
		bool visible = true;
		unsigned long long owner = 0; // 本体の Entity キー（同じ本体の歯車をまとめる）
	};

	// 送風機1つ。
	struct Wind
	{
		DirectX::XMFLOAT3 fanCenter{};
		DirectX::XMFLOAT3 flowAxis{ 0.0f, 1.0f, 0.0f };
		float fanRadius = 1.0f;
		float gap = 0.0f;        // 送風機から本体の手前の面までの距離（m）
		float intensity = 0.0f;  // 風の強さ 0..1
		float flowSign = 1.0f;   // 風の向き（flowAxis に沿って +1 / -1）
		bool visible = true;
		unsigned long long owner = 0;
	};

	struct Frame
	{
		std::vector<Gear> gears;
		std::vector<Wind> winds;
		bool valid = false; // このフレームに sys_MoverMotiveFx が積んだか
	};

	inline Frame& Current()
	{
		static Frame frame;
		return frame;
	}

	inline void Begin()
	{
		Frame& f = Current();
		f.gears.clear();
		f.winds.clear();
		f.valid = true;
	}

	inline void Invalidate()
	{
		Frame& f = Current();
		f.gears.clear();
		f.winds.clear();
		f.valid = false;
	}
}
