#include "Pch.h"
#include "Scr/Game/StageSelect/sys_StageSelectCrystalFx.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockState.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockDraw.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectProgress.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLayout.h"
#include "Scr/Game/StageSelect/StageSelectSignals.h"

using namespace StageSelectRuntime;
using namespace StageSelectSignals;

#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"

// =================================================================
// 水晶玉
// =================================================================
namespace
{

	// PNGに sRGB / gAMA / iCCP チャンクがあるか。あると WIC が *_SRGB 形式で返し、
	// エンジンの読み込み（Texture.cpp の Convert）で一度リニア化された上に sRGB の SRV でも
	// デコードされるため、画像が暗く濃く出る。水晶ではこの時だけ読んだ値を1回分戻す。
	bool PngHasColorSpaceChunk(const std::string& path)
	{
		static std::unordered_map<std::string, bool> cache;
		if (const auto it = cache.find(path); it != cache.end()) return it->second;
		bool found = false;
		std::ifstream in(Win32PathUtils::Utf8ToFsPath(path), std::ios::binary);
		unsigned char sig[8]{};
		if (in && in.read(reinterpret_cast<char*>(sig), 8) && sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G')
		{
			for (int guard = 0; guard < 64; ++guard)
			{
				unsigned char head[8]{};
				if (!in.read(reinterpret_cast<char*>(head), 8)) break;
				const uint32_t length = (uint32_t(head[0]) << 24) | (uint32_t(head[1]) << 16) | (uint32_t(head[2]) << 8) | uint32_t(head[3]);
				const std::string type(reinterpret_cast<const char*>(head + 4), 4);
				if (type == "IDAT" || type == "IEND") break;
				if (type == "sRGB" || type == "gAMA" || type == "iCCP") { found = true; break; }
				in.seekg(static_cast<std::streamoff>(length) + 4, std::ios::cur); // データ + CRC
			}
		}
		cache[path] = found;
		return found;
	}
}


class ECS::sys_StageSelectCrystalFx::RuntimeState
{
public:
	HRShader::StageCrystalShader shader;
	std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	int lastSelected = -1;
	float selectTime = 0.0f;

	float Now() const
	{
		const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
		// きらめきや揺らぎの位相に使う。長時間放置でfloatの精度が落ちないよう折り返す。
		return std::fmod(t, 3600.0f);
	}
};

ECS::sys_StageSelectCrystalFx::sys_StageSelectCrystalFx()
	: m_state(std::make_unique<RuntimeState>())
{}

ECS::sys_StageSelectCrystalFx::~sys_StageSelectCrystalFx() = default;

namespace
{
	using CrystalParams = HRShader::StageCrystalShader::Params;

	// 1フレームで全水晶に共通の値。
	struct CrystalFrame
	{
		CrystalParams base{};
		float now = 0.0f;
		float screenHeight = 1.0f;
		float screenAspect = 1.0f;
		// ワールド切り替えの影（cmp_PersonaBackdrop）。影が届いた水晶から、沈みながら消える。
		bool floodActive = false;
		float floodRadius = 0.0f;
		DirectX::XMFLOAT2 floodOrigin{ 0.0f, 0.0f };
	};

	struct CrystalDrawItem
	{
		CrystalParams params;
		std::string imagePath;
		float distance = 0.0f;
		float radiusPx = 0.0f;
	};

	// カメラの向き・位置と画角を、水晶のレイトレースに渡す形へ。投影行列が壊れていれば false。
	bool BuildCrystalCameraParams(const Camera& camera, CrystalParams& base)
	{
		using namespace DirectX;
		const auto& cam = camera.GetCameraMatrix();
		const auto& proj = camera.GetProjMatrix();
		if (!(std::fabs(proj._11) > 1.0e-6f) || !(std::fabs(proj._22) > 1.0e-6f)) return false;
		const auto normalized = [](float x, float y, float z)
		{
			XMFLOAT3 v{};
			XMStoreFloat3(&v, XMVector3Normalize(XMVectorSet(x, y, z, 0.0f)));
			return v;
		};
		// カメラ行列は LH。行0=右、行1=上、行2=前、行3=位置。
		base.cameraRight = normalized(cam._11, cam._12, cam._13);
		base.cameraUp = normalized(cam._21, cam._22, cam._23);
		base.cameraForward = normalized(cam._31, cam._32, cam._33);
		base.cameraPosition = XMFLOAT3(cam._41, cam._42, cam._43);
		base.tanHalfX = 1.0f / proj._11;
		base.tanHalfY = 1.0f / proj._22;
		return true;
	}

	void FindActiveWorldFlood(ECS::World& world, CrystalFrame& frame)
	{
		world.View<ECS::cmp_PersonaBackdrop>([&](ECS::Entity, ECS::cmp_PersonaBackdrop& bd)
		{
			if (frame.floodActive || !bd.enabled || !bd.runtimeFloodActive) return;
			frame.floodActive = true;
			frame.floodRadius = bd.runtimeFloodRadius;
			frame.floodOrigin = bd.runtimeFloodOrigin;
		});
	}

	// 選択中の水晶を走る光の帯の進み具合 (0 なら走っていない)。
	float ComputeSelectedSweep(const cmp_StageSelectCarousel& carousel, float sinceSelect)
	{
		const float len = carousel.crystalSweepSeconds;
		const float period = carousel.crystalSweepInterval > 0.0f ? carousel.crystalSweepInterval + len : 0.0f;
		const float t = period > 0.0f ? std::fmod(sinceSelect, period) : sinceSelect;
		return t < len ? (std::max)(t / len, 0.0001f) : 0.0f;
	}

	// Carousel の見た目設定はどの水晶でも同じなので、Carousel ごとに1回だけ Params へ写す。
	void ApplyCarouselCrystalLook(const cmp_StageSelectCarousel& carousel, CrystalParams& params)
	{
		params.imageZoom = carousel.crystalImageZoom;
		params.imageBrightness = carousel.crystalImageBrightness;
		params.refraction = carousel.crystalRefraction;
		params.chromatic = carousel.crystalChromatic;
		params.ior = carousel.crystalIor;
		params.highlight = carousel.crystalHighlight;
		params.envStrength = carousel.crystalEnvStrength;
		params.caustic = carousel.crystalCaustic;
		params.sparkle = carousel.crystalSparkle;
		params.halo = carousel.crystalHalo;
		params.edgeDarken = carousel.crystalEdgeDarken;
		params.vibrance = carousel.crystalVibrance;
		params.compensateTonemap = carousel.crystalCompensateTonemap;
		params.contactShadow = carousel.crystalContactShadow;
		params.baseCaustic = carousel.crystalBaseCaustic;
		params.grading = ShaderManager::Instance().PostProcess().GetColorGradingSettings();
		params.lockedBlurLod = carousel.crystalLockedBlur;
		params.glassColor = ToLinear4(carousel.crystalGlassColor);
		params.glowColor = ToLinear4(carousel.crystalGlowColor);
	}

	// 影の縁が水晶に届いていれば、薄くしながら画面の下へ沈める。完全に飲み込まれたら false (描かない)。
	bool ApplyWorldFloodToCrystal(const CrystalFrame& frame, DirectX::FXMVECTOR toCenter, float depth,
		float worldRadius, float radiusPx, CrystalParams& params)
	{
		using namespace DirectX;
		const CrystalParams& base = frame.base;
		// 画面上の位置（中心が原点・縦を1・+Yが下）で、影の縁がどこまで来たかを見る。
		const float sx = XMVectorGetX(XMVector3Dot(toCenter, XMLoadFloat3(&base.cameraRight))) / (depth * base.tanHalfX);
		const float sy = XMVectorGetX(XMVector3Dot(toCenter, XMLoadFloat3(&base.cameraUp))) / (depth * base.tanHalfY);
		const float ax = sx * 0.5f * frame.screenAspect - frame.floodOrigin.x;
		const float ay = -sy * 0.5f - frame.floodOrigin.y;
		const float dist = std::sqrt(ax * ax + ay * ay);
		// 縁が水晶の手前に来た所から、水晶が飲み込まれ終わるまで。
		const float radiusScreen = radiusPx / frame.screenHeight;
		const float swallowed = std::clamp((frame.floodRadius - (dist - radiusScreen)) / (radiusScreen * 2.0f + 0.04f), 0.0f, 1.0f);
		const float eased = swallowed * swallowed * (3.0f - 2.0f * swallowed);
		if (eased >= 0.999f) return false;
		params.opacity *= 1.0f - eased;
		// 沈む: 画面の下方向（カメラの下）へ、半径ぶんほど落とす。
		const XMVECTOR down = XMVectorScale(XMLoadFloat3(&base.cameraUp), -worldRadius * 1.1f * eased);
		XMStoreFloat3(&params.center, XMVectorAdd(XMLoadFloat3(&params.center), down));
		if (params.hasBase) XMStoreFloat3(&params.baseCenter, XMVectorAdd(XMLoadFloat3(&params.baseCenter), down));
		return true;
	}

	// i 番目のドームに重ねる水晶の描画内容。ドームが無い・画面外・影に飲まれた時は false。
	bool BuildCrystalDrawItem(ECS::World& world, const cmp_StageSelectCarousel& carousel, int i, const CrystalFrame& frame,
		const CrystalParams& carouselParams, float selectedSweep, CrystalDrawItem& item)
	{
		using namespace DirectX;
		const std::string& domeName = carousel.domeEntityNames[static_cast<size_t>(i)];
		if (domeName.empty()) return false;
		const ECS::Entity dome = ResolveNamedEntity(world, ECS::Entity{}, domeName);
		if (!dome.IsValid() || !world.IsAlive(dome)) return false;
		CrystalFit fit{};
		if (!ResolveCrystalFit(world, dome, carousel, fit)) return false;

		const CrystalParams& base = frame.base;
		const XMVECTOR toCenter = XMVectorSubtract(XMLoadFloat3(&fit.center), XMLoadFloat3(&base.cameraPosition));
		item.distance = XMVectorGetX(XMVector3Length(toCenter));
		const float depth = XMVectorGetX(XMVector3Dot(toCenter, XMLoadFloat3(&base.cameraForward)));
		// カメラの後ろへ回り込んだもの（で、カメラを飲み込んでいないもの）は描かない。
		if (depth <= 0.0f && item.distance > fit.radius) return false;
		// 画面上の水晶の直径（px）から、画像のミップの段を決める。
		// 1912pxの画像を数百pxへ縮めて読むと、細かい模様がちらついて安っぽく見えるため。
		const float radiusPx = (depth > 1.0e-4f) ? fit.radius / (depth * base.tanHalfY) * (frame.screenHeight * 0.5f) : frame.screenHeight;
		// 構図の外へ縮んでいく途中のドームは、画面上で1px未満になったら描かない。
		if (radiusPx < 1.0f) return false;

		CrystalParams& params = item.params;
		params = carouselParams;
		params.center = fit.center;
		params.radius = fit.radius;
		params.hasBase = fit.hasBase;
		params.baseCenter = fit.baseCenter;
		params.baseRadius = fit.baseRadius;

		const float rail = carousel.RailCoordinate(i, carousel.runtimeVisualIndex);
		const bool selected = (i == carousel.runtimeSelectedIndex);
		const bool locked = carousel.runtimeWorldLocked || !carousel.IsEntrySelectable(i);
		params.focus = std::clamp(1.0f - std::fabs(rail), 0.0f, 1.0f);
		// 鎖が締まった瞬間・錠前が落ちた瞬間に、選択中の水晶がわずかにきゅっと縮む。
		if (selected && locked && carousel.lockWrapCrystal)
		{
			const float squeeze = carousel.runtimeLockShake;
			params.radius *= 1.0f - 0.03f * squeeze * squeeze;
		}
		params.locked = locked ? 1.0f : 0.0f;
		params.sweep = (selected && !locked) ? selectedSweep : 0.0f;
		params.seed = 0.37f + static_cast<float>(i) * 1.618f;

		if (frame.floodActive && depth > 1.0e-4f && !ApplyWorldFloodToCrystal(frame, toCenter, depth, fit.radius, radiusPx, params))
			return false;
		item.radiusPx = radiusPx;
		item.imagePath = fit.imagePath;
		return true;
	}

	// 画像を読み (無ければ白で代用)、画面上の大きさに合うミップ段を選んで描く。
	void DrawCrystalItem(HRShader::StageCrystalShader& shader, CrystalDrawItem& item)
	{
		std::shared_ptr<Texture> image = LoadLockTexture(item.imagePath);
		const bool hasImage = image && image->GetSrvGpuHandle().ptr != 0;
		if (!hasImage) image = LoadLockTexture("Asset/Texture/white.png");
		if (!image) return;

		uint32_t texW = 0;
		uint32_t texH = 0;
		image->GetSize(texW, texH);
		item.params.imageAspect = (texW > 0 && texH > 0) ? static_cast<float>(texW) / static_cast<float>(texH) : 16.0f / 9.0f;
		if (hasImage && texH > 0 && item.radiusPx > 1.0f)
		{
			const float texelsAcross = static_cast<float>(texH) / item.params.imageZoom;
			item.params.imageLod = (std::max)(std::log2(texelsAcross / (item.radiusPx * 2.0f)), 0.0f);
		}
		item.params.imageDoubleDecoded = hasImage && PngHasColorSpaceChunk(item.imagePath);
		shader.Draw(item.params, *image, hasImage);
	}
}

void ECS::sys_StageSelectCrystalFx::DrawSprite2D(ECS::World& world)
{
	if (!m_state) return;
	const Camera* camera = Camera::GetActiveCamera();
	if (!camera) return;

	CrystalFrame frame;
	if (!BuildCrystalCameraParams(*camera, frame.base)) return;
	frame.now = m_state->Now();
	frame.base.time = frame.now;
	frame.screenHeight = static_cast<float>((std::max)(Dx12Device::Instance().GetHeight(), 1u));
	frame.screenAspect = static_cast<float>((std::max)(Dx12Device::Instance().GetWidth(), 1u)) / frame.screenHeight;
	FindActiveWorldFlood(world, frame);

	std::vector<CrystalDrawItem> items;
	world.View<cmp_StageSelectCarousel>([&](ECS::Entity, cmp_StageSelectCarousel& carousel)
	{
		if (!carousel.enabled || !carousel.crystalEnabled) return;

		// 選択が変わったら光の帯を走らせ直す。
		if (carousel.runtimeSelectedIndex != m_state->lastSelected)
		{
			m_state->lastSelected = carousel.runtimeSelectedIndex;
			m_state->selectTime = frame.now;
		}
		const float selectedSweep = ComputeSelectedSweep(carousel, (std::max)(frame.now - m_state->selectTime, 0.0f));

		CrystalParams carouselParams = frame.base;
		ApplyCarouselCrystalLook(carousel, carouselParams);

		items.clear();
		const int count = carousel.EntryCountSafe();
		for (int i = 0; i < count; ++i)
		{
			CrystalDrawItem item{};
			if (BuildCrystalDrawItem(world, carousel, i, frame, carouselParams, selectedSweep, item)) items.push_back(std::move(item));
		}

		// 遠いものから描く。手前の水晶の暈が奥の水晶へ正しく重なる。
		std::sort(items.begin(), items.end(), [](const CrystalDrawItem& a, const CrystalDrawItem& b) { return a.distance > b.distance; });
		for (auto& item : items) DrawCrystalItem(m_state->shader, item);
	});
}

namespace HRGen_sys_StageSelectCrystalFx
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_StageSelectCrystalFx);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_StageSelectCrystalFx>(); }
}

void Register_sys_StageSelectCrystalFx(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_StageSelectCrystalFx, 506, &HRGen_sys_StageSelectCrystalFx::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_StageSelectCrystalFx::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_StageSelectCrystalFx::kTypeKey);
		host.Log(message.c_str());
	}
}
