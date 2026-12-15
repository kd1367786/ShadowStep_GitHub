#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <cstdint>

#include "Framework/ECS/ECSWorld.h"
#include "Framework/Graphics/Geometry/Polygon.h"
#include "Framework/HotReload/HotReloadPluginAPI.h"
#include "Scr/Common/Effect/cmp_EffectEmitter.h"

class Texture;

namespace ECS
{
class sys_EffectEmitter final : public ECS::ISystem
{
public:
	ECS::SystemPhaseMask GetPhaseMask() const override
	{
		return ECS::PhaseBit(ECS::SystemPhase::Update) |
			ECS::PhaseBit(ECS::SystemPhase::Draw) |
			ECS::PhaseBit(ECS::SystemPhase::Sprite2D) |
			ECS::PhaseBit(ECS::SystemPhase::EditorPreview);
	}

	void Update(ECS::World& world, float dt) override;

	// Editモードでは通常のUpdateフェーズが実行されない。
	// Inspectorの「再生」要求とPNG/TGA Flipbookの時間更新だけを
	// EditorPreviewで同じ再生経路へ流し、配置中でもVFXを確認できるようにする。
	void EditorPreview(ECS::World& world, float dt) override
	{
		Update(world, dt);
	}

	void Draw(ECS::World& world) override;
	void DrawSprite2D(ECS::World& world) override;
	DrawPhase3D CollectActiveDrawPhases(ECS::World& world) override;

	// シーン内のエフェクト（Effekseer / 連番画像）を先に読み込んでおく。初めて再生した瞬間に固まらないようにする。
	void Warmup(ECS::World& world);

private:
	struct FlipbookGridInfo
	{
		int columns = 1;
		int rows = 1;
		int frameCount = 1;
		std::uint32_t textureWidth = 0;
		std::uint32_t textureHeight = 0;
	};

	bool EnsureFlipbookQuad();
	FlipbookGridInfo ResolveFlipbookGrid(const cmp_EffectEmitter::Cue& cue);
	std::shared_ptr<Texture> ResolveFlipbookTexture(const std::string& path);
	bool ResolveAutoAlphaFromLuminance(const std::string& path);

	Polygon3D m_flipbookQuad;
	bool m_flipbookQuadReady = false;
	std::unordered_map<std::string, std::weak_ptr<Texture>> m_flipbookTextureCache;
	std::unordered_map<std::string, bool> m_autoAlphaFromLuminanceCache;
	std::unordered_map<std::string, FlipbookGridInfo> m_flipbookGridCache;
};
} // namespace ECS

// 旧コードとの互換名。HotReload の登録キーと公開APIを維持します。
using sys_EffectEmitter = ECS::sys_EffectEmitter;

void Register_sys_EffectEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene);
