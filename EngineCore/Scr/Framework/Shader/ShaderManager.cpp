#include "Pch.h"
#include "ShaderManager.h"

bool ShaderManager::Init()
{
	if (!m_standard.Init())   return false;
	if (!m_sprite2D.Init())   return false;
	if (!m_post.Init())       return false;
	// 粒のまとめ描きは無くても動く（使う側が1枚ずつの描画へ戻す）ので、失敗しても起動は止めない。
	(void)m_screenParticles.Init();

	// Persist newly compiled driver PSOs once, so the next Visual Studio/application launch can
	// keep the compatibility hook; cross-process Pipeline Library loading is disabled for D3D12Core stability.
	FlushGraphicsPipelineStateDiskCache();
	return true;
}

void ShaderManager::Term()
{
	Dx12Device::Instance().WaitForGpu();
	// Persist any PSOs that were created lazily after startup as well.
	FlushGraphicsPipelineStateDiskCache();

	m_screenParticles.Term();
	m_post.Term();
	m_sprite2D.Term();
	m_standard.Term();
}


ShaderManager& ShaderManager::Instance()
{
	static ShaderManager s_instance;
	return s_instance;
}
