#include "Pch.h"
#include "Scr/Common/Puppet2D/sys_Puppet2D.h"

#include <chrono>
#include <cmath>
#include <unordered_map>

#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Device/Sprite2DPassTarget.h"
#include "Framework/Scene/SceneManager.h"
#include "Scr/Common/Puppet2D/Puppet2D.h"
#include "Scr/Common/Puppet2D/Puppet2DRenderer.h"
#include "Scr/Common/Puppet2D/RivePuppet.h"
#include "Scr/Common/Puppet2D/cmp_Puppet2D.h"
#include "Scr/Common/Shader/FullscreenShader2D/HotReloadFullscreenShader2D.h"

// =====================================================================
// sys_Puppet2D
//
// Update   : リグを読み、動かす側の依頼（表情・モーション・視線・口パク）を Controller へ渡して進め、ポーズを作る。
// Sprite2D : ポーズを別の描画先（正方形）へ描き、Puppet2DFrame_PS で丸い台座・後光・縁取りと一緒に画面へ重ねる。
//
// 枠の作り（途切れないように）:
//   - パペットは枠の内側（ふちの内側の線）で切り抜き、金のふちは最後に一周まるごと重ねる。
//     頭や手がふちの上に重なって、ふちが途中で切れて見えることが無い。
//   - パペットの絵の外側は「透明」として読む（端の色を引き伸ばさない）。絵の四角の端で切れた線が出ない。
//   - 縁取りは周りを 24 方向・2 段で調べて太らせる。方向の数が少ないと、細い所で点線のように途切れる。
// =====================================================================
namespace
{
	constexpr const char* kFrameShaderPath = "HotReloadSamplePlugin/Scr/Common/Puppet2D/Puppet2DFrame_PS.hlsl";
	// この下の *.riv は、起動してすぐ別スレッドで取り込んで1回描いておく（rive のシェーダーのコンパイルを先に済ませる）
	constexpr const char* kRiveWarmDir = "Asset/Puppet2D";

	float Approach(float current, float target, float rate, float dt)
	{
		return current + (target - current) * (1.0f - std::exp(-rate * dt));
	}

	float EaseOutBack(float t)
	{
		t = std::clamp(t, 0.0f, 1.0f);
		const float c1 = 1.70158f, c3 = c1 + 1.0f;
		return 1.0f + c3 * std::pow(t - 1.0f, 3.0f) + c1 * std::pow(t - 1.0f, 2.0f);
	}

	float RealDeltaSeconds(std::chrono::steady_clock::time_point& last)
	{
		const auto now = std::chrono::steady_clock::now();
		float step = std::chrono::duration<float>(now - last).count();
		last = now;
		if (!std::isfinite(step) || step < 0.0f) step = 0.0f;
		return (std::min)(step, 0.1f);
	}

	bool IsCurrentSceneWorld(ECS::World& world)
	{
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		return scene && &scene->GetECS() == &world;
	}

	bool EndsWith(const std::string& s, const char* suffix)
	{
		const size_t n = std::strlen(suffix);
		if (s.size() < n) return false;
		for (size_t i = 0; i < n; ++i)
			if (std::tolower(static_cast<unsigned char>(s[s.size() - n + i])) != suffix[i]) return false;
		return true;
	}

	// ---- Rive（*.riv）で動かす時の、cmp_Puppet2D の依頼 → ステートマシンの入力 ----
	// 表情の名前 → 入力 "mood" の番号（make_ghost_riv.py の MOODS と同じ順）
	int RiveMoodIndex(const std::string& expression)
	{
		static const char* kMoods[] = { "", "proud", "happy", "worried", "surprised", "thinking" };
		for (int i = 0; i < static_cast<int>(std::size(kMoods)); ++i)
			if (expression == kMoods[i]) return i;
		return 0;
	}

	// モーションの名前 → 入力の名前（Puppet2D と Rive で名前が違うものだけ）
	const char* RiveInputName(const std::string& motion)
	{
		if (motion == "point_left") return "pointL";
		if (motion == "point_right") return "pointR";
		return motion.c_str();
	}

	// Rive の描画先（8bit RGBA。rive は UAV にも書くので両方を許可）と、読むための SRV
	struct RiveTarget
	{
		Microsoft::WRL::ComPtr<ID3D12Resource> texture;
		Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srvHeap;
		D3D12_GPU_DESCRIPTOR_HANDLE srv{};
		D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
		uint32_t width = 0, height = 0;

		bool Ensure(ID3D12Device* dev, uint32_t wantW, uint32_t wantH)
		{
			if (texture && width == wantW && height == wantH) return true;
			texture.Reset();
			srvHeap.Reset();
			D3D12_HEAP_PROPERTIES heap{};
			heap.Type = D3D12_HEAP_TYPE_DEFAULT;
			D3D12_RESOURCE_DESC desc{};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
			desc.Width = wantW;
			desc.Height = wantH;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
			if (FAILED(dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture))))
				return false;
			D3D12_DESCRIPTOR_HEAP_DESC hd{};
			hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
			hd.NumDescriptors = 1;
			hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
			if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srvHeap)))) { texture.Reset(); return false; }
			D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
			sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
			sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			sv.Texture2D.MipLevels = 1;
			dev->CreateShaderResourceView(texture.Get(), &sv, srvHeap->GetCPUDescriptorHandleForHeapStart());
			srv = srvHeap->GetGPUDescriptorHandleForHeapStart();
			state = D3D12_RESOURCE_STATE_COMMON;
			width = wantW;
			height = wantH;
			return true;
		}

		void Transition(ID3D12GraphicsCommandList* cmd, D3D12_RESOURCE_STATES to)
		{
			if (state == to || !texture) return;
			D3D12_RESOURCE_BARRIER b{};
			b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			b.Transition.pResource = texture.Get();
			b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			b.Transition.StateBefore = state;
			b.Transition.StateAfter = to;
			cmd->ResourceBarrier(1, &b);
			state = to;
		}
	};

	// 1つのパペットの実体（GPU の資源を持つので、コンポーネントではなくシステムが持つ）
	struct Instance
	{
		std::string path;
		bool loadTried = false;
		bool loaded = false;
		bool drawFailed = false;
		// ---- Puppet2D（*.puppet.json） ----
		Puppet2D::Rig rig;               // Controller が指すので動かさない（unique_ptr で持つ）
		Puppet2D::Controller controller;
		Puppet2D::Pose pose;
		Puppet2D::Renderer renderer;
		// ---- Rive（*.riv） ----
		bool isRive = false;
		std::shared_ptr<RivePuppet> rive;
		std::shared_ptr<RiveTarget> riveTarget;
		int riveMood = -1;
		bool riveTalking = false;
		bool riveTalkingSet = false;
		float riveLookX = 0.0f, riveLookY = 0.0f;

		HRShader::FullscreenShader2D frame;
		std::string idlePlaying;
		float time = 0.0f;
		float show = 0.0f;
		float showAnim = 1.0f;           // 出てくる演出の進み（はねる）
		bool shownLast = false;
		bool seen = false;
		// true: GPU を待ち終えているので、その場で手放してよい（システムの終了・シーンの切り替え）
		bool releaseNow = false;

		~Instance()
		{
			// Rive の資源は GPU が使い終わってから手放す（このフレームの描画でまだ使っているかもしれない）。
			// 遅れて手放す処理はプラグインの中のコードなので、プラグインを外す時（システムの終了）には使わず、
			// GPU を待ってからその場で手放す（releaseNow）。
			if (!rive && !riveTarget) return;
			if (releaseNow) return;
			struct Keep { std::shared_ptr<RivePuppet> rive; std::shared_ptr<RiveTarget> target; };
			auto keep = std::make_shared<Keep>(Keep{ std::move(rive), std::move(riveTarget) });
			try
			{
				auto& device = Dx12Device::Instance();
				if (device.GetDevice()) device.DeferSharedRelease(std::move(keep), Dx12Device::GetFrameCount() + 1);
			}
			catch (...) {}
		}
	};
}

struct ECS::sys_Puppet2D::Runtime
{
	ECS::World* world = nullptr;
	uint64_t sceneSerial = 0;
	std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
	std::unordered_map<ECS::Entity, std::unique_ptr<Instance>, ECS::EntityHash> instances;
	bool warmupStarted = false;

	Instance& Get(ECS::Entity e)
	{
		auto& slot = instances[e];
		if (!slot) slot = std::make_unique<Instance>();
		return *slot;
	}

	// 全部まとめて捨てる。Rive があれば GPU を待ってから、その場で手放す。
	void ClearAll()
	{
		bool hasRive = false;
		for (auto& [e, inst] : instances) hasRive = hasRive || inst->rive || inst->riveTarget;
		if (hasRive)
		{
			try
			{
				auto& device = Dx12Device::Instance();
				if (device.GetDevice()) device.WaitForGpu(2000);
			}
			catch (...) {}
			for (auto& [e, inst] : instances) inst->releaseNow = true;
		}
		instances.clear();
	}

	~Runtime() { ClearAll(); }
};

ECS::sys_Puppet2D::sys_Puppet2D() : m_runtime(std::make_unique<Runtime>()) {}
ECS::sys_Puppet2D::~sys_Puppet2D() = default;

void ECS::sys_Puppet2D::Update(ECS::World& world, float dt)
{
	(void)dt;
	if (world.IsInitializationPass() || !IsCurrentSceneWorld(world)) return;
	Runtime& r = *m_runtime;

	// rive の描画を別スレッドで先に作っておく（2回目からは何もしない）。
	// パペットのあるシーンに入った時に、シェーダーのコンパイルで画面が止まらないようにする。
	if (!r.warmupStarted)
	{
		r.warmupStarted = true;
		try { RivePuppet::StartSharedWarmup(Dx12Device::Instance().GetDevice(), kRiveWarmDir); }
		catch (...) {}
	}

	// シーンが変わったら、前のシーンのパペットは捨てる（Entity の番号が別物になるため）。
	const uint64_t serial = SceneManager::Instance().GetSceneChangeSerial();
	if (r.world != &world || r.sceneSerial != serial)
	{
		r.ClearAll();
		r.world = &world;
		r.sceneSerial = serial;
	}

	// 時間停止・巻き戻し中もなめらかに動かすため、実時間で進める。
	const float step = RealDeltaSeconds(r.last);
	for (auto& [e, inst] : r.instances) inst->seen = false;

	world.ViewAll<ECS::cmp_Puppet2D>([&](ECS::Entity e, ECS::cmp_Puppet2D& c)
		{
			Instance* inst = &r.Get(e);
			inst->seen = true;

			// 読み直し（パスが変わった・再読み込みを押した・シーンから読み直した）
			if (c.runtimeReloadRequest || inst->path != c.puppetPath)
			{
				c.runtimeReloadRequest = false;
				auto& slot = r.instances[e];
				slot = std::make_unique<Instance>();
				inst = slot.get();
				inst->seen = true;
				inst->path = c.puppetPath;
			}

			if (!inst->loadTried && !c.puppetPath.empty())
			{
				inst->loadTried = true;
				std::string error;
				inst->isRive = EndsWith(c.puppetPath, ".riv");
				if (inst->isRive)
				{
					// .riv はここではファイルを読むだけ。取り込みは共有の描画の準備ができてから（下の Prepare）。
					inst->rive = std::make_shared<RivePuppet>();
					inst->loaded = inst->rive->LoadFile(c.puppetPath, error);
				}
				else
				{
					inst->loaded = inst->rig.Load(c.puppetPath, error);
					if (inst->loaded) inst->controller.Bind(inst->rig);
				}
				c.runtimeError = error;
				if (inst->loaded)
					Debug::Logger::Instance().Info("Puppet2D", "Loaded: %s", c.puppetPath.c_str());
				if (!error.empty())
					Debug::Logger::Instance().Error("Puppet2D", "%s", error.c_str());
			}
			c.runtimeLoaded = inst->loaded;

			// ---- 出し入れ ----
			const bool visible = c.enabled && (c.runtimeShowTarget < 0.0f ? c.startVisible : c.runtimeShowTarget > 0.5f);
			if (visible && !inst->shownLast) inst->showAnim = 0.0f;
			inst->shownLast = visible;
			inst->show = Approach(inst->show, visible ? 1.0f : 0.0f, visible ? 6.0f : 9.0f, step);
			if (!visible && inst->show < 0.004f) inst->show = 0.0f;
			inst->showAnim = (std::min)(inst->showAnim + step / 0.55f, 1.0f);
			c.runtimeShow = inst->show;
			c.runtimeFlash = (std::max)(c.runtimeFlash - step * 1.8f, 0.0f);

			if (!inst->loaded)
			{
				c.runtimeMotionRequests.clear();
				c.runtimeStopRequests.clear();
				c.runtimeParamAdds.clear();
				c.runtimeLookSet = false;
				return;
			}

			inst->time += step;

			// ---- Rive: 依頼をステートマシンの入力へ直して進める ----
			if (inst->isRive)
			{
				RivePuppet& rv = *inst->rive;
				// 共有の描画の準備ができていれば取り込む（先に取り込んである物を使うので、すぐ終わる）
				if (!rv.IsReady())
				{
					std::string error;
					if (rv.Prepare(error))
					{
						c.runtimeArtboardW = rv.ArtboardWidth();
						c.runtimeArtboardH = rv.ArtboardHeight();
					}
					else if (!error.empty())
					{
						c.runtimeError = error;
						Debug::Logger::Instance().Error("Puppet2D", "%s", error.c_str());
						inst->loaded = false;
						c.runtimeLoaded = false;
						return;
					}
				}
				// 取り込み前は入力の種類が分からないので、ゴーストの作りに合わせて決める
				const auto isBool = [&](const char* name)
					{
						if (rv.HasBool(name)) return true;
						if (rv.HasTrigger(name)) return false;
						return std::strcmp(name, "panic") == 0;
					};
				for (const std::string& name : c.runtimeStopRequests)
				{
					const char* input = RiveInputName(name);
					if (isBool(input)) rv.SetBool(input, false);
				}
				for (const std::string& name : c.runtimeMotionRequests)
				{
					const char* input = RiveInputName(name);
					if (isBool(input)) rv.SetBool(input, true);
					else rv.FireTrigger(input);
				}
				c.runtimeStopRequests.clear();
				c.runtimeMotionRequests.clear();

				const int mood = RiveMoodIndex(c.runtimeExpressionSet ? c.runtimeExpression : c.expression);
				if (mood != inst->riveMood) { rv.SetNumber("mood", static_cast<float>(mood)); inst->riveMood = mood; }
				if (!inst->riveTalkingSet || c.runtimeTalking != inst->riveTalking)
				{
					rv.SetBool("talking", c.runtimeTalking);
					inst->riveTalking = c.runtimeTalking;
					inst->riveTalkingSet = true;
				}
				// 足す値は、同じ名前の Number 入力へそのまま入れる
				for (const auto& [id, value] : c.runtimeParamAdds) rv.SetNumber(id.c_str(), value);
				c.runtimeParamAdds.clear();

				float lookX = 0.0f, lookY = 0.0f;
				if (c.runtimeLookSet) { lookX = c.runtimeLookX; lookY = c.runtimeLookY; }
				else if (c.autoLook)
				{
					const float t = inst->time;
					lookX = std::sin(t * 0.7f) * 0.5f + std::sin(t * 1.9f) * 0.15f;
					lookY = std::sin(t * 0.5f + 1.0f) * 0.3f;
				}
				c.runtimeLookSet = false;
				// 視線はなめらかに追う（ステートマシンのブレンドは入力の値をそのまま使うため）
				inst->riveLookX = Approach(inst->riveLookX, std::clamp(lookX, -1.0f, 1.0f), 8.0f, step);
				inst->riveLookY = Approach(inst->riveLookY, std::clamp(lookY, -1.0f, 1.0f), 8.0f, step);
				rv.SetNumber("lookX", inst->riveLookX);
				rv.SetNumber("lookY", inst->riveLookY);

				rv.Advance(step);
				return;
			}

			Puppet2D::Controller& ctl = inst->controller;

			// ---- 動かす側の依頼 ----
			for (const std::string& name : c.runtimeStopRequests) ctl.StopMotion(name);
			for (const std::string& name : c.runtimeMotionRequests) ctl.PlayMotion(name);
			c.runtimeStopRequests.clear();
			c.runtimeMotionRequests.clear();
			ctl.SetExpression(c.runtimeExpressionSet ? c.runtimeExpression : c.expression);
			for (const auto& [id, value] : c.runtimeParamAdds) ctl.AddParam(id, value);
			c.runtimeParamAdds.clear();
			ctl.SetTalking(c.runtimeTalking);

			if (c.runtimeLookSet)
			{
				ctl.SetLook(c.runtimeLookX, c.runtimeLookY);
			}
			else if (c.autoLook)
			{
				const float t = inst->time;
				ctl.SetLook(std::sin(t * 0.7f) * 0.5f + std::sin(t * 1.9f) * 0.15f, std::sin(t * 0.5f + 1.0f) * 0.3f);
			}
			else
			{
				ctl.SetLook(0.0f, 0.0f);
			}
			c.runtimeLookSet = false;

			// ---- 待機モーション（ループ） ----
			if (inst->idlePlaying != c.idleMotion)
			{
				if (!inst->idlePlaying.empty()) ctl.StopMotion(inst->idlePlaying);
				inst->idlePlaying = c.idleMotion;
			}
			if (!c.idleMotion.empty() && !ctl.IsMotionPlaying(c.idleMotion)) ctl.PlayMotion(c.idleMotion, false);

			ctl.Update(step);
			inst->pose.Evaluate(inst->rig, ctl.Values());
		});

	// 消えた Entity のパペットを捨てる
	for (auto it = r.instances.begin(); it != r.instances.end();)
	{
		if (!it->second->seen || !world.IsAlive(it->first)) it = r.instances.erase(it);
		else ++it;
	}
}

void ECS::sys_Puppet2D::DrawSprite2D(ECS::World& world)
{
	Runtime& r = *m_runtime;
	if (r.world != &world || r.sceneSerial != SceneManager::Instance().GetSceneChangeSerial()) return;
	if (r.instances.empty()) return;

	D3D12_CPU_DESCRIPTOR_HANDLE passRtv{};
	uint32_t passW = 0, passH = 0;
	if (!Sprite2DPassTarget::Get(passRtv, passW, passH) || passW == 0 || passH == 0) return;

	// 画面のピクセル ↔ HUD 座標（1920x1080 基準・中心原点・+Y が上）
	const float scale = (std::min)(static_cast<float>(passW) / 1920.0f, static_cast<float>(passH) / 1080.0f);
	const float vw = static_cast<float>(passW) / scale;
	const float vh = static_cast<float>(passH) / scale;

	world.ViewAll<ECS::cmp_Puppet2D>([&](ECS::Entity e, ECS::cmp_Puppet2D& c)
		{
			const auto found = r.instances.find(e);
			if (found == r.instances.end()) return;
			Instance& inst = *found->second;

			// 動かす側が決めた、このフレームの置き場所（Place）。読んだら戻す（次のフレームはまた決めてもらう）。
			const bool placed = c.runtimePlaced;
			const float opacity = placed ? std::clamp(c.runtimeOpacity, 0.0f, 1.0f) : 1.0f;
			c.runtimePlaced = false;

			// ---- 止まる位置と、すべり込む向き ----
			float x = c.offsetX, y = c.offsetY, slideX = 0.0f, slideY = 0.0f;
			if (placed)
			{
				x = c.runtimePlaceX;
				y = c.runtimePlaceY;
			}
			else switch (c.anchor)
			{
			case ECS::cmp_Puppet2D::Anchor_BottomLeft: x = -vw * 0.5f + c.offsetX; y = -vh * 0.5f + c.offsetY; slideX = -1.0f; break;
			case ECS::cmp_Puppet2D::Anchor_BottomRight: x = vw * 0.5f - c.offsetX; y = -vh * 0.5f + c.offsetY; slideX = 1.0f; break;
			case ECS::cmp_Puppet2D::Anchor_TopLeft: x = -vw * 0.5f + c.offsetX; y = vh * 0.5f - c.offsetY; slideX = -1.0f; break;
			case ECS::cmp_Puppet2D::Anchor_TopRight: x = vw * 0.5f - c.offsetX; y = vh * 0.5f - c.offsetY; slideX = 1.0f; break;
			default: slideY = -1.0f; break;
			}
			c.runtimeScreenX = x;
			c.runtimeScreenY = y;

			if (inst.show * opacity <= 0.004f || !inst.loaded || inst.drawFailed) return;
			if (!inst.isRive && inst.pose.items.empty()) return;
			if (inst.isRive && !inst.rive->IsReady()) return; // 共有の描画の準備中（Update で取り込む）

			if (!placed)
			{
				const float slide = (1.0f - EaseOutBack(inst.shownLast ? inst.showAnim : inst.show)) * c.slideDistance;
				x += slideX * slide;
				y += slideY * slide;
			}

			// 絵の四角（HUD 座標）。横長にできるのは Rive だけ（Puppet2D の描画先は正方形）。
			const float drawW = (std::max)(placed ? c.runtimePlaceW : c.drawSize, 1.0f);
			float drawH = placed ? c.runtimePlaceH : (c.drawHeight > 0.0f ? c.drawHeight : drawW);
			if (!inst.isRive) drawH = drawW;
			drawH = (std::max)(drawH, 1.0f);

			if (!inst.frame.IsReady())
			{
				HRShader::FullscreenShader2D::BuildDesc desc{};
				desc.name = "Puppet2DFrame";
				desc.pixelShaderFile = kFrameShaderPath;
				desc.useTexture = true;
				if (!inst.frame.Init(desc))
				{
					c.runtimeError = inst.frame.GetLastError();
					Debug::Logger::Instance().Error("Puppet2D", "%s", c.runtimeError.c_str());
					inst.drawFailed = true;
					return;
				}
			}

			// ---- 別の描画先へパペットを描く ----
			const uint32_t targetSize = static_cast<uint32_t>(std::clamp(c.targetSize, 128, 2048));
			// 横長の時は、幅を targetSize にして高さを絵の比率に合わせる
			const uint32_t targetH = static_cast<uint32_t>(std::clamp(std::round(static_cast<float>(targetSize) * drawH / drawW), 16.0f, 2048.0f));
			ID3D12DescriptorHeap* srvHeap = nullptr;
			D3D12_GPU_DESCRIPTOR_HANDLE srv{};
			if (inst.isRive)
			{
				auto& device = Dx12Device::Instance();
				ID3D12GraphicsCommandList* cmd = device.GetCmdList();
				if (!inst.riveTarget) inst.riveTarget = std::make_shared<RiveTarget>();
				if (!cmd || !inst.riveTarget->Ensure(device.GetDevice(), targetSize, targetH))
				{
					c.runtimeError = "Rive: create render target failed";
					Debug::Logger::Instance().Error("Puppet2D", "%s", c.runtimeError.c_str());
					inst.drawFailed = true;
					return;
				}
				// rive は描画先を COMMON で受け取り、COMMON に戻す
				inst.riveTarget->Transition(cmd, D3D12_RESOURCE_STATE_COMMON);
				// フレーム番号: rive の描画は全パペットで共有なので、エンジンのフェンスの値を使う。
				// このフレームの記録は GetNextFenceValue で知らされ、完了した値までは GPU が使い終わっている。
				const uint64_t frameNumber = (std::max)(static_cast<uint64_t>(device.GetNextFenceValue()), uint64_t(1));
				const uint64_t safeFrame = (std::min)(static_cast<uint64_t>(device.GetCompletedFenceValue()), frameNumber - 1);
				std::string error;
				ID3D12Resource* texture = inst.riveTarget->texture.Get();
				// fitArtboard: アートボード全体を描画先いっぱいに。そうでなければ view* の正方形の範囲を映す。
				const bool ok = (c.fitArtboard || targetH != targetSize)
					? inst.rive->RenderFit(device.GetDevice(), cmd, texture, targetSize, targetH, frameNumber, safeFrame, error)
					: inst.rive->Render(device.GetDevice(), cmd, texture, targetSize,
						c.viewCenterX, c.viewCenterY, c.viewSize, frameNumber, safeFrame, error);
				// rive が書き換えた描画先・ビューポート・ヒープを、2D パスの状態へ戻す
				Sprite2DPassTarget::Restore(cmd);
				device.BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
				if (!ok)
				{
					if (!error.empty())
					{
						c.runtimeError = error;
						Debug::Logger::Instance().Error("Puppet2D", "%s", error.c_str());
						inst.drawFailed = true;
					}
					return;
				}
				inst.riveTarget->Transition(cmd, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
				c.runtimeArtboardW = inst.rive->ArtboardWidth();
				c.runtimeArtboardH = inst.rive->ArtboardHeight();
				srvHeap = inst.riveTarget->srvHeap.Get();
				srv = inst.riveTarget->srv;
			}
			else
			{
				if (!inst.renderer.EnsureReady(targetSize))
				{
					c.runtimeError = inst.renderer.GetLastError();
					Debug::Logger::Instance().Error("Puppet2D", "%s", c.runtimeError.c_str());
					inst.drawFailed = true;
					return;
				}
				if (!inst.renderer.Render(inst.rig, inst.pose, c.viewCenterX, c.viewCenterY, c.viewSize)) return;
				srvHeap = inst.renderer.GetSrvHeap();
				srv = inst.renderer.GetSrv();
			}

			// ---- 枠ごと画面へ重ねる ----
			HRShader::FullscreenShader2D::DrawConstants k{};
			k.data0 = { static_cast<float>(passW), static_cast<float>(passH), scale, std::clamp(inst.show * opacity, 0.0f, 1.0f) };
			k.data1 = { x, y, drawW, inst.time };
			// 縁取りの太さは HUD 座標 → 絵の UV へ直して渡す（描画先の解像度に左右されない）
			k.data2 = { c.frameRadius, c.ringWidth, c.outlineWidth / drawW, std::clamp(c.runtimeFlash, 0.0f, 1.0f) };
			k.data3 = { c.drawFrame ? 1.0f : 0.0f, (c.drawFrame && c.clipToFrame) ? 1.0f : 0.0f, c.glowWidth, static_cast<float>(targetSize) };
			// x: 1 なら絵は sRGB の値のまま（Rive は 8bit の描画先へ、色を線形に直さずに描く）
			// y: 絵の高さ（HUD 座標）, z: 描画先の高さ（ピクセル）。正方形なら幅と同じ
			const uint32_t texH = inst.isRive ? targetH : targetSize;
			k.data4 = { inst.isRive ? 1.0f : 0.0f, drawH, static_cast<float>(texH), 0.0f };
			k.color0 = c.plateTopColor;
			k.color1 = c.plateBottomColor;
			k.color2 = c.ringColor;
			k.color3 = c.outlineColor;
			k.color4 = c.glowColor;
			inst.frame.DrawWithTexture(k, srvHeap, srv);
			HRShader::FullscreenShader2D::RestoreSpriteCompatibleState();
		});
}

// プラグインを外す時に呼ぶ。GPU を待ってから、rive の共有の描画を手放す（準備中ならその終わりを待つ）。
void Puppet2D_ShutdownRive()
{
	try
	{
		auto& device = Dx12Device::Instance();
		if (device.GetDevice()) device.WaitForGpu(2000);
	}
	catch (...) {}
	RivePuppet::ShutdownShared();
}

namespace HRGen_sys_Puppet2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_Puppet2D);

	static void InstallFeature(ECS::World& world) { world.AddSystem<sys_Puppet2D>(); }
}

void Register_sys_Puppet2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	// 2D UI（510〜517）と案内役の頭脳（518）の後、日焼けの重ね（520）の前に描く。
	if (host.RegisterEcsInstaller)
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_Puppet2D, 519, &HRGen_sys_Puppet2D::InstallFeature);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_Puppet2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_Puppet2D::kTypeKey);
		host.Log(message.c_str());
	}
}
