#pragma once
#include <Effekseer.h>
#include <EffekseerRendererDX12.h>

#pragma comment(lib, "Effekseer.lib")
#pragma comment(lib, "EffekseerRendererDX12.lib")

class EffekseerPlayer final
{
public:
	EffekseerPlayer() = default;
	~EffekseerPlayer() = default;

	EffekseerPlayer(const EffekseerPlayer&) = delete;
	EffekseerPlayer& operator=(const EffekseerPlayer&) = delete;
	EffekseerPlayer(EffekseerPlayer&&) = delete;
	EffekseerPlayer& operator=(EffekseerPlayer&&) = delete;

	bool Initialize(int maxSpriteCount = 2000);
	void Shutdown();

	// 仮：毎フレーム呼ぶ想定（今はUpdateだけ）
	void Update(float deltaSeconds);

	// 仮：再生要求（今は未実装扱いの戻り値のみ）
	int PlayDummy();

	bool IsInitialized() const;

private:
	Effekseer::ManagerRef m_manager;
};
