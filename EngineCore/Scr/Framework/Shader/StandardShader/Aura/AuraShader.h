#pragma once

// モデルの形に沿って光る縁（オーラ）専用のPSO。
//
// 不透明を描き終えた後に additive で重ねる。頂点の押し出しと縁取りの計算は
// Aura_VS / Aura_PS 側が持っていて、ここはPSOの用意だけを行う。
// 描画先RTは呼び出し側が決めるため、通常の画面と明るさ抽出RTで同じPSOを使い回せる。
class AuraShader
{
public:
	AuraShader() = default;
	~AuraShader() = default;
	bool Init(ID3D12Device* dev, ID3D12RootSignature* commonRootSig);
	void Term();

	// 深度テストあり。壁の裏に回ったオーラは隠れる。
	void Begin(ID3D12GraphicsCommandList* cmd) const;
	// 深度テストなし。ジャンプ先の誘導など、遮蔽物越しに見せたい時だけ使う。
	void BeginThroughWall(ID3D12GraphicsCommandList* cmd) const;
	bool IsReady() const { return m_psoDepthTested.Get() != nullptr; }
	void End() const {}

private:
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoDepthTested;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoThroughWall;
};
