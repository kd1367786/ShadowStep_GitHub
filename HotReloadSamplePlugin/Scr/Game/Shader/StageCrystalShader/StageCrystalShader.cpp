#include "Pch.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"

namespace HRShader
{
	bool StageCrystalShader::EnsureReady()
	{
		if (m_shader.IsReady()) return true;

		FullscreenShader2D::BuildDesc desc{};
		desc.name = "HotReloadStageCrystal";
		desc.pixelShaderFile = "HotReloadSamplePlugin/Scr/Game/Shader/StageCrystalShader/StageCrystal_PS.hlsl";
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.useTexture = true;
		// ドームは最大8個。1フレームで水晶ごとに別の値で描くので、その数だけ定数の枠を持つ。
		desc.maxDrawsPerFrame = 16;
		// 色調補正の逆算に使う値を後ろの枠へ載せる。
		desc.extendedConstants = true;
		return m_shader.Init(desc);
	}

	void StageCrystalShader::Draw(const Params& params, const Texture& texture, bool hasImage)
	{
		if (!EnsureReady()) return;
		if (!(params.radius > 0.0f) || !std::isfinite(params.radius)) return;

		const D3D12_GPU_DESCRIPTOR_HANDLE srv = texture.GetSrvGpuHandle();
		if (srv.ptr == 0) return;

		auto clampFinite = [](float v, float lo, float hi, float fallback)
		{
			return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
		};

		FullscreenShader2D::DrawConstantsEx ex{};
		FullscreenShader2D::DrawConstants& cb = ex.base;
		cb.data0 = { params.cameraPosition.x, params.cameraPosition.y, params.cameraPosition.z,
			std::isfinite(params.time) ? params.time : 0.0f };
		cb.data1 = {
			params.cameraRight.x * params.tanHalfX,
			params.cameraRight.y * params.tanHalfX,
			params.cameraRight.z * params.tanHalfX,
			clampFinite(params.imageAspect, 0.1f, 10.0f, 16.0f / 9.0f) };
		cb.data2 = {
			params.cameraUp.x * params.tanHalfY,
			params.cameraUp.y * params.tanHalfY,
			params.cameraUp.z * params.tanHalfY,
			clampFinite(params.focus, 0.0f, 1.0f, 1.0f) };
		cb.data3 = { params.cameraForward.x, params.cameraForward.y, params.cameraForward.z,
			clampFinite(params.opacity, 0.0f, 1.0f, 1.0f) };
		cb.data4 = { params.center.x, params.center.y, params.center.z, params.radius };

		cb.color0 = params.glassColor;
		cb.color0.w = clampFinite(params.locked, 0.0f, 1.0f, 0.0f);
		cb.color1 = params.glowColor;
		cb.color1.w = clampFinite(params.halo, 0.0f, 4.0f, 0.0f);
		cb.color2 = {
			clampFinite(params.imageZoom, 0.1f, 10.0f, 0.62f),
			clampFinite(params.refraction, 0.0f, 1.0f, 1.0f),
			clampFinite(params.chromatic, 0.0f, 0.2f, 0.0f),
			clampFinite(params.imageBrightness, 0.0f, 4.0f, 1.0f) };
		cb.color3 = {
			clampFinite(params.highlight, 0.0f, 4.0f, 1.0f),
			clampFinite(params.caustic, 0.0f, 4.0f, 0.0f),
			clampFinite(params.sparkle, 0.0f, 4.0f, 0.0f),
			std::isfinite(params.seed) ? params.seed : 0.0f };
		cb.color4 = {
			clampFinite(params.imageLod, 0.0f, 14.0f, 0.0f),
			clampFinite(params.envStrength, 0.0f, 4.0f, 1.0f),
			clampFinite(params.lockedBlurLod, 0.0f, 8.0f, 3.0f),
			clampFinite(params.sweep, 0.0f, 1.0f, 0.0f) };
		cb.color5 = {
			clampFinite(params.edgeDarken, 0.0f, 1.0f, 0.85f),
			clampFinite(params.vibrance, 0.0f, 1.0f, 0.5f),
			clampFinite(params.ior, 1.0f, 3.0f, 1.30f) * (hasImage ? 1.0f : -1.0f),
			params.imageDoubleDecoded ? 1.0f : 0.0f };

		const auto& g = params.grading;
		ex.extra[0] = { g.contrast, g.saturation, g.temperature, g.tint };
		ex.extra[1] = { g.shadowLift, g.shadowThreshold, g.exposure, params.compensateTonemap ? 1.0f : 0.0f };
		ex.extra[2] = { g.lift.x, g.lift.y, g.lift.z, 0.0f };
		ex.extra[3] = { g.gamma.x, g.gamma.y, g.gamma.z, 0.0f };
		ex.extra[4] = { g.gain.x, g.gain.y, g.gain.z, 0.0f };
		ex.extra[5] = { params.baseCenter.x, params.baseCenter.y, params.baseCenter.z,
			(params.hasBase && std::isfinite(params.baseRadius)) ? (std::max)(params.baseRadius, 0.0f) : 0.0f };
		ex.extra[6] = { clampFinite(params.contactShadow, 0.0f, 1.0f, 0.55f), clampFinite(params.baseCaustic, 0.0f, 2.0f, 0.35f), 0.0f, 0.0f };

		m_shader.DrawWithTexture(ex, gSrvAllocator.GetHeap(), srv);
		// 後に続く cmp_SpriteRenderer や鎖の描画のため、エンジン本来のスプライト用PSOへ戻す。
		// （互換PSOだと、スプライトの効果モードなどが効かない）
		ShaderManager::Instance().Sprite2D().Rebind();
	}

	void StageCrystalShader::Term()
	{
		m_shader.Term();
	}
}
