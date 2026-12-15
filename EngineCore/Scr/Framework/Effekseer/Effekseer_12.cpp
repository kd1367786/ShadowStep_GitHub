#include "Pch.h"
#include "Effekseer_12.h"

bool EffekseerPlayer::Initialize(int maxSpriteCount)
{
	if (m_manager != nullptr)
	{
		return true;
	}

	if (maxSpriteCount <= 0)
	{
		maxSpriteCount = 1;
	}

	m_manager = Effekseer::Manager::Create(maxSpriteCount);
	return (m_manager != nullptr);
}

void EffekseerPlayer::Shutdown()
{
	m_manager.Reset();
}

void EffekseerPlayer::Update(float deltaSeconds)
{
	if (m_manager == nullptr)
	{
		return;
	}

	// EffekseerのUpdateはフレーム単位が基本なので、簡易的に60fps換算
	const float dt = (deltaSeconds > 0.0f) ? deltaSeconds : (1.0f / 60.0f);
	const int frames = std::max(1, static_cast<int>(dt * 60.0f + 0.5f));

	m_manager->Update(frames);
}

int EffekseerPlayer::PlayDummy()
{
	// まだEffectロード/Renderer未接続なので実際には再生しない
	// 呼び出し側が「呼べる」ことだけ確認する用途
	return -1;
}

bool EffekseerPlayer::IsInitialized() const
{
	return (m_manager != nullptr);
}
