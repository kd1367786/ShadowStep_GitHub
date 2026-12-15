#pragma once
#include "Framework/Core/EngineCoreAPI.h"
#include "Pch.h"
#include "Framework/Graphics/Device/Dx12Device.h"
#include "Framework/Shader/StandardShader/StandardShader.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Framework/Shader/PostProcessShader/PostProcessShader.h"
#include "Framework/Graphics/Particles/ScreenParticleRenderer.h"

class ENGINECORE_API ShaderManager
{
public:
	static ShaderManager& Instance();

	bool Init();
	void Term();

	StandardShader& Standard() { return m_standard; }
	SpriteShader& Sprite2D() { return m_sprite2D; }
	PostProcessShader& PostProcess() { return m_post; }
	// 画面上の粒（CPU / GPU パーティクル）をまとめて描く。初期化に失敗しても IsReady() が false になるだけで、他の描画は続く。
	ScreenParticleRenderer& ScreenParticles() { return m_screenParticles; }

private:
	ShaderManager() = default;
	~ShaderManager() = default;

	ShaderManager(const ShaderManager&) = delete;
	ShaderManager& operator=(const ShaderManager&) = delete;

	StandardShader    m_standard;
	SpriteShader    m_sprite2D;
	PostProcessShader m_post;
	ScreenParticleRenderer m_screenParticles;
};
