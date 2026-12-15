// 宇宙の空に浮かぶ天体（巨星・輪・衛星・遠くの小さな惑星・小惑星）を glTF メッシュで描く。
//
// 以前は Skybox_PS.hlsl の中で球を解析的に描いていたが、形と模様を glTF へ移した。
//   モデル   : Asset/Model/MyGame/エフェクト/SpaceBodies/*.gltf（同じフォルダの make_space_bodies.py が作る）
//   シェーダー: Skybox/SkyBody.hlsl
// 銀河・流れ星・彗星・明るい星は、従来どおり Skybox_PS.hlsl が描く。
//
// 描き方:
//   空を描いた直後（DrawSkybox の最後）に、空と同じ遠平面の深度で重ねる。深度は書かないので、
//   地形やキャラクター（深度プリパスで埋まった画素）の裏には出ない。位置はカメラ相対（無限遠）。
//   天体どうしの前後は、奥から順に描いて決める。輪は巨星の奥の半分と手前の半分に分けて 2 回描く。
//
// 動き（以前のシェーダーと同じ周期）:
//   天体の時計 = gSkySpaceBodies.x（ゲーム内時刻の積算。早送り・巻き戻しで進み・戻る）
//   巨星の自転 4 時間、衛星の公転 12 時間（潮汐固定）、遠くの惑星の自転 6 時間。小惑星は実時間でゆっくり回る。

#include "StandardShader.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <d3dcompiler.h>

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Core/Logger.h"
#include "Framework/Graphics/Geometry/Model.h"
#include "Framework/Graphics/Pipeline/PipelineState.h"
#include "Framework/Shader/ShaderBytecodeCache.h"

using namespace DirectX;

namespace
{
	constexpr float kTau = 6.28318530718f;
	constexpr wchar_t kSkyBodyShaderPath[] = L"EngineCore/Scr/Framework/Shader/StandardShader/Skybox/SkyBody.hlsl";

	// SkyBody.hlsl の描き方（gRing.w）。
	enum SkyBodyMode : int
	{
		Mode_GasGiant = 0,
		Mode_Ring = 1,
		Mode_Moon = 2,
		Mode_FarPlanet = 3,
		Mode_Asteroid = 4,
		Mode_Halo = 5,
	};

	// ワールドごとの配置と配色（0,1,2）。模様の色はテクスチャ側（make_space_bodies.py の VARIANTS）。
	// 輪の内径・外径は Ring_*.gltf の形と同じ値にすること（巨星に落ちる輪の影の計算に使う）。
	struct SkyBodyVariant
	{
		XMFLOAT3 planetDir;    // 巨星の中心の向き
		float    planetRadius; // 見かけの半径（単位球上）
		XMFLOAT3 axis;         // 自転軸（輪の面の法線）
		XMFLOAT3 band0;        // 巨星のいちばん明るい帯（衛星の夜側の照り返し）
		XMFLOAT3 atmosphere;   // 大気の縁の色
		XMFLOAT3 ringColor;    // 輪の色（巨星の夜側の照り返し）
		float    ringInner;
		float    ringOuter;
		float    ringOpacity;
		float    moonPhase;    // 公転の始まりの角度
		XMFLOAT3 farDir;       // 遠くの小さな惑星
		float    farRadius;
		XMFLOAT3 farColor;     // 遠くの惑星の縁の光
	};

	const SkyBodyVariant kSkyBodyVariants[3] = {
		// World1: 琥珀の巨星。薄紫がかった白い輪。
		{ { 0.70f, 0.42f, 0.63f }, 0.085f, { 0.30f, 1.0f, -0.20f },
		  { 0.98f, 0.86f, 0.66f }, { 1.00f, 0.74f, 0.46f }, { 0.94f, 0.86f, 0.98f },
		  1.35f, 2.35f, 0.80f, 0.6f,
		  { -0.62f, 0.45f, -0.64f }, 0.055f, { 0.42f, 0.86f, 0.96f } },
		// World2: 青い氷の巨星。細く明るい輪。
		{ { -0.74f, 0.42f, 0.58f }, 0.080f, { -0.30f, 1.0f, 0.22f },
		  { 0.78f, 0.95f, 1.00f }, { 0.45f, 0.85f, 1.00f }, { 0.86f, 0.95f, 1.00f },
		  1.55f, 2.15f, 0.75f, 2.4f,
		  { 0.66f, 0.42f, -0.62f }, 0.055f, { 1.00f, 0.66f, 0.36f } },
		// World3: 紫の嵐の巨星。金の太い輪。
		{ { 0.18f, 0.46f, -0.91f }, 0.090f, { 0.22f, 1.0f, 0.34f },
		  { 0.92f, 0.70f, 0.98f }, { 0.85f, 0.55f, 1.00f }, { 1.00f, 0.84f, 0.54f },
		  1.30f, 2.45f, 0.85f, 4.1f,
		  { -0.70f, 0.40f, 0.59f }, 0.06f, { 0.55f, 0.95f, 0.80f } },
	};

	// 巨星のまわりを漂う小惑星。巨星の向きに垂直な面の上に、衛星の軌道より外へ散らす。
	struct SkyAsteroid
	{
		int   shape;       // Asteroid_{shape}.gltf
		float angle;       // 巨星のまわりの角度
		float distance;    // 巨星の中心からの距離（巨星の半径 = 1）
		float lift;        // 面から少し浮かせる量（巨星の半径 = 1）
		float radius;      // 大きさ（巨星の半径 = 1）
		float tumbleSpeed; // 転がる速さ（ラジアン/秒）
		XMFLOAT3 tumbleAxis;
	};

	const SkyAsteroid kSkyAsteroids[] = {
		{ 0, 0.35f, 4.6f,  0.30f, 0.17f, 0.21f, { 0.3f, 1.0f, 0.2f } },
		{ 1, 0.80f, 5.4f, -0.45f, 0.11f, 0.33f, { 1.0f, 0.2f, 0.4f } },
		{ 2, 1.15f, 4.9f,  0.10f, 0.14f, 0.17f, { 0.1f, 0.6f, 1.0f } },
		{ 0, 1.70f, 6.2f,  0.55f, 0.08f, 0.41f, { 0.8f, 0.8f, 0.1f } },
		{ 1, 2.60f, 5.0f, -0.20f, 0.20f, 0.12f, { 0.2f, 1.0f, 0.9f } },
		{ 2, 3.30f, 5.8f,  0.40f, 0.10f, 0.29f, { 1.0f, 0.5f, 0.0f } },
		{ 0, 4.05f, 4.4f, -0.35f, 0.12f, 0.24f, { 0.5f, 0.1f, 1.0f } },
		{ 1, 4.70f, 6.5f,  0.15f, 0.15f, 0.15f, { 0.9f, 0.3f, 0.6f } },
		{ 2, 5.50f, 5.2f, -0.50f, 0.09f, 0.37f, { 0.0f, 1.0f, 0.3f } },
	};

	XMVECTOR Normalize3(const XMFLOAT3& v)
	{
		return XMVector3Normalize(XMLoadFloat3(&v));
	}

	XMFLOAT4 ToFloat4(FXMVECTOR v, float w)
	{
		XMFLOAT4 out;
		XMStoreFloat4(&out, XMVectorSetW(v, w));
		return out;
	}

	// SkyBody.hlsl / 以前の Skybox_PS と同じ接空間の作り方。
	void BuildTangentFrame(FXMVECTOR n, XMVECTOR& t, XMVECTOR& b)
	{
		const float ny = XMVectorGetY(n);
		const XMVECTOR ref = (std::fabs(ny) < 0.95f) ? XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f) : XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
		t = XMVector3Normalize(XMVector3Cross(ref, n));
		b = XMVector3Cross(n, t);
	}

	// モデルの +Y を axis へ向ける回転（最短の回転）。
	XMMATRIX RotationYTo(FXMVECTOR axis)
	{
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const float d = XMVectorGetX(XMVector3Dot(up, axis));
		if (d > 0.9999f) return XMMatrixIdentity();
		if (d < -0.9999f) return XMMatrixRotationX(XM_PI);
		const XMVECTOR c = XMVector3Normalize(XMVector3Cross(up, axis));
		return XMMatrixRotationAxis(c, std::acos(std::clamp(d, -1.0f, 1.0f)));
	}

	XMFLOAT3 Lerp3(const XMFLOAT3& a, const XMFLOAT3& b, float t)
	{
		return XMFLOAT3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
	}

	std::shared_ptr<ModelData> LoadSkyBodyModel(const char* fileName)
	{
		const std::string pathUtf8 = std::string("Asset/Model/MyGame/エフェクト/SpaceBodies/") + fileName;
		const std::filesystem::path path(std::u8string(pathUtf8.begin(), pathUtf8.end()));
		std::shared_ptr<ModelData> model = AssetsDX12::Instance().LoadModel(path);
		if (!model || model->GetMeshParts().empty())
		{
			Debug::Logger::Instance().Warn("StandardShader", "Sky body model could not be loaded: %s", pathUtf8.c_str());
			return nullptr;
		}
		return model;
	}

	bool CompileSkyBodyShader(const char* entry, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& out)
	{
		UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG) && !(defined(PROJECT1_RELEASE_DIRECT_DEBUG_LIKE) && PROJECT1_RELEASE_DIRECT_DEBUG_LIKE)
		flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif
		Microsoft::WRL::ComPtr<ID3DBlob> errors;
		const HRESULT hr = CachedD3DCompileFromFile(kSkyBodyShaderPath, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
			entry, target, flags, 0, out.ReleaseAndGetAddressOf(), errors.ReleaseAndGetAddressOf());
		if (FAILED(hr))
		{
			if (errors) Debug::Logger::Instance().Error("StandardShader", "%s", static_cast<const char*>(errors->GetBufferPointer()));
			return false;
		}
		return true;
	}
} // namespace

bool StandardShader::InitSkyBodyPipelines(ID3D12Device* dev)
{
	if (!dev || !m_rootSignature) return false;

	Microsoft::WRL::ComPtr<ID3DBlob> vs;
	Microsoft::WRL::ComPtr<ID3DBlob> ps;
	if (!CompileSkyBodyShader("VSMain", "vs_5_0", vs) || !CompileSkyBodyShader("PSMain", "ps_5_0", ps))
	{
		Debug::Logger::Instance().Warn("StandardShader", "Sky body shader failed to compile. Space bodies are not drawn.");
		return false;
	}

	// メッシュの頂点（SimpleVertex / StaticMeshVertexGPU は先頭の並びが同じ）。
	static const D3D12_INPUT_ELEMENT_DESC kInput[] =
	{
		{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, (UINT)offsetof(SimpleVertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, (UINT)offsetof(SimpleVertex, normal),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
		{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,    0, (UINT)offsetof(SimpleVertex, texcoord), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
	};

	struct PsoSpec { SkyBodyPso slot; BlendMode blend; D3D12_CULL_MODE cull; };
	const PsoSpec specs[SkyBodyPso_Count] = {
		{ SkyBodyPso_AlphaCullBack,  BlendMode::Alpha,    D3D12_CULL_MODE_BACK },
		{ SkyBodyPso_AlphaCullFront, BlendMode::Alpha,    D3D12_CULL_MODE_FRONT }, // 鏡に映った側（上下反転で表裏が入れ替わる）
		{ SkyBodyPso_AlphaCullNone,  BlendMode::Alpha,    D3D12_CULL_MODE_NONE },  // 輪（両面）
		{ SkyBodyPso_AddCullBack,    BlendMode::Additive, D3D12_CULL_MODE_BACK },
		{ SkyBodyPso_AddCullFront,   BlendMode::Additive, D3D12_CULL_MODE_FRONT },
	};

	bool ok = true;
	for (const PsoSpec& spec : specs)
	{
		GraphicsPipelineDesc desc{};
		desc.inputElements = kInput;
		desc.inputElementCount = _countof(kInput);
		desc.rtvFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
		desc.dsvFormat = DXGI_FORMAT_D32_FLOAT;
		desc.numRenderTargets = 1;
		desc.topologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		desc.cullMode = spec.cull;
		// 遠平面のわずか手前に描き、物の裏には出さない。
		// 不透明な天体（Alpha）は深度を書く: 太陽のグレアが「天体に隠れた太陽」を判定できるようにするため。
		// 加算の大気の光（Halo）は形の外側に広がる淡い光なので、書くと太陽を隠したことになってしまう。書かない。
		desc.depthMode = (spec.blend == BlendMode::Alpha) ? DepthMode::ZEnable : DepthMode::ZWriteDisable;
		desc.blendMode = spec.blend;
		Microsoft::WRL::ComPtr<ID3D12PipelineState> pso;
		if (CreateGraphicsPipelineState(dev, m_rootSignature.Get(), desc, vs.Get(), ps.Get(), pso))
			m_skyBodyPso[spec.slot] = pso;
		else
			ok = false;
	}
	return ok;
}

void StandardShader::ReleaseSkyBodyResources()
{
	for (auto& pso : m_skyBodyPso) pso.Reset();
	for (auto& set : m_skyBodyModels) set = SkyBodyModelSet{};
	for (auto& m : m_skyAsteroidModels) m.reset();
	m_skyAsteroidModelsAttempted = false;
}

void StandardShader::EnsureSkyBodyModels(int variant)
{
	variant = std::clamp(variant, 0, kSkyBodyVariantCount - 1);
	SkyBodyModelSet& set = m_skyBodyModels[variant];
	if (!set.attempted)
	{
		// 読めなかった時に毎フレーム読み直さないよう、1 回だけ試す。
		set.attempted = true;
		const std::string v = std::to_string(variant);
		set.planet = LoadSkyBodyModel(("Planet_" + v + ".gltf").c_str());
		set.ring = LoadSkyBodyModel(("Ring_" + v + ".gltf").c_str());
		set.moon = LoadSkyBodyModel(("Moon_" + v + ".gltf").c_str());
		set.farPlanet = LoadSkyBodyModel(("FarPlanet_" + v + ".gltf").c_str());
	}
	if (!m_skyAsteroidModelsAttempted)
	{
		m_skyAsteroidModelsAttempted = true;
		for (int i = 0; i < kSkyAsteroidShapeCount; ++i)
			m_skyAsteroidModels[i] = LoadSkyBodyModel(("Asteroid_" + std::to_string(i) + ".gltf").c_str());
	}
}

void StandardShader::DrawSkyBodies(ID3D12GraphicsCommandList* cmd)
{
	if (!cmd || !m_skyBodyPso[SkyBodyPso_AlphaCullBack]) return;

	const LightConstantBuffer& L = m_lightData;
	// 天体は時刻の空（Time of Day）の宇宙側にだけ出る（Skybox_PS と同じ掛け方）。
	const float space = std::clamp(L.skySpaceParams.x, 0.0f, 1.0f);
	const float skyBlend = std::clamp(L.timeOfDayParams.x, 0.0f, 1.0f);
	const float amount = std::clamp(L.skySpaceBodies.y, 0.0f, 1.0f) * space * skyBlend;
	if (!(amount > 0.0005f)) return;

	const int variant = std::clamp(static_cast<int>(std::lround(L.skySpaceBodies.z)), 0, kSkyBodyVariantCount - 1);
	const SkyBodyModelSet& set = m_skyBodyModels[variant];
	if (!set.planet) return; // まだ読んでいない（SetSpaceSkyBodies で読む）か、読めなかった

	const SkyBodyVariant& cfg = kSkyBodyVariants[variant];
	const float clock = L.skySpaceBodies.x;
	const float realTime = L.skyCloudMotion.x;
	const float mirror = std::clamp(L.skySpaceBodies.w, 0.0f, 1.0f);
	const float sunset = std::clamp(L.timeOfDayParams.z, 0.0f, 1.0f);

	// 太陽の光。夕方は赤く、宇宙なので太陽が地平線の下でも届く。
	XMVECTOR sunDir = XMVector3Normalize(XMVectorSet(L.skySunDirection.x, L.skySunDirection.y, L.skySunDirection.z, 0.0f));
	if (XMVector3Equal(sunDir, XMVectorZero()) || XMVector3IsNaN(sunDir)) sunDir = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
	const XMFLOAT3 sunLight3 = Lerp3(XMFLOAT3(1.00f, 0.95f, 0.88f), XMFLOAT3(1.18f, 0.66f, 0.40f), sunset);
	const float exposure = L.environmentExposure * L.skyboxIntensity;

	SkyBodyConstants base{};
	base.sunDir = ToFloat4(sunDir, amount);
	base.sunLight = XMFLOAT4(sunLight3.x * 1.05f, sunLight3.y * 1.05f, sunLight3.z * 1.05f, exposure);
	base.fill = XMFLOAT4(
		0.020f + L.skySpaceNebulaColorA.x * 0.05f,
		0.024f + L.skySpaceNebulaColorA.y * 0.05f,
		0.040f + L.skySpaceNebulaColorA.z * 0.05f,
		mirror);
	base.atmos = XMFLOAT4(cfg.atmosphere.x, cfg.atmosphere.y, cfg.atmosphere.z, realTime);
	base.tint = XMFLOAT4(1.0f, 1.0f, 1.0f, 0.0f);
	base.extra = XMFLOAT4(0.0f, 0.0f, 0.0f, L.iblRotationY);

	// ---- 巨星・輪 ----
	const XMVECTOR C = Normalize3(cfg.planetDir);
	const float R = cfg.planetRadius;
	const XMVECTOR axis = Normalize3(cfg.axis);
	const XMMATRIX toAxis = RotationYTo(axis);
	base.planet = ToFloat4(C, R);
	base.axis = ToFloat4(axis, cfg.ringInner);
	base.ring = XMFLOAT4(cfg.ringOuter, cfg.ringOpacity, 0.0f, 0.0f);

	const float spin = clock * (kTau / 4.0f) + realTime * 0.006f;
	const XMMATRIX planetWorld = XMMatrixScaling(R, R, R) * XMMatrixRotationY(spin) * toAxis * XMMatrixTranslationFromVector(C);
	const XMMATRIX ringWorld = XMMatrixScaling(R, R, R) * toAxis * XMMatrixTranslationFromVector(C);
	const XMMATRIX haloWorld = XMMatrixScaling(R * 1.35f, R * 1.35f, R * 1.35f) * XMMatrixTranslationFromVector(C);

	// ---- 衛星。巨星の赤道から少し傾いた面を公転し、いつも同じ面を巨星へ向ける ----
	const XMVECTOR moonAxis = XMVector3Normalize(XMVectorAdd(axis, XMVectorSet(0.18f, 0.0f, -0.12f, 0.0f)));
	XMVECTOR m1, m2;
	BuildTangentFrame(moonAxis, m1, m2);
	const float orbit = clock * (kTau / 12.0f) + cfg.moonPhase;
	const XMVECTOR moonCenter = XMVectorAdd(C,
		XMVectorScale(XMVectorAdd(XMVectorScale(m1, std::cos(orbit)), XMVectorScale(m2, std::sin(orbit))), R * 3.4f));
	const float moonRadius = R * 0.36f;
	const XMMATRIX moonWorld = XMMatrixScaling(moonRadius, moonRadius, moonRadius)
		* RotationYTo(moonAxis) * XMMatrixRotationAxis(moonAxis, orbit) * XMMatrixTranslationFromVector(moonCenter);
	const bool moonBehind = XMVectorGetX(XMVector3Length(moonCenter)) > XMVectorGetX(XMVector3Length(C));

	// ---- 遠くの小さな惑星 ----
	const XMVECTOR farC = Normalize3(cfg.farDir);
	const XMVECTOR farSpinAxis = XMVector3Normalize(XMVectorSet(0.2f, 1.0f, 0.1f, 0.0f));
	const XMMATRIX farWorld = XMMatrixScaling(cfg.farRadius, cfg.farRadius, cfg.farRadius)
		* XMMatrixRotationY(clock * (kTau / 6.0f)) * RotationYTo(farSpinAxis) * XMMatrixTranslationFromVector(farC);

	// ---- 描く ----（出力先とビューポートは、空を描いた時のまま）
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, m_materialHeap.GetHeap());
	cmd->SetGraphicsRootSignature(m_rootSignature.Get());
	BindHzbTable(cmd);
	cmd->SetGraphicsRootConstantBufferView(0, m_cbCamera.GetGpuAddress(CameraCBIndex(m_activeFrame, 0)));
	cmd->SetGraphicsRootConstantBufferView(2, m_cbLight.GetGpuAddress(m_activeFrame));

	uint32_t slot = 0;
	auto draw = [&](const std::shared_ptr<ModelData>& model, const XMMATRIX& world, XMVECTOR center, float radius,
		int mode, SkyBodyPso pso, float ringHalf, const XMFLOAT3& tint, const XMFLOAT3& extra, bool mirrored,
		const Texture* secondTexture)
		{
			if (!model || slot >= kSkyBodyDrawsPerFrame || !m_skyBodyPso[pso]) return;
			const ModelData::MeshPart& part = model->GetMeshParts().front();
			SkyBodyConstants c = base;
			XMStoreFloat4x4(&c.model, world);
			c.body = ToFloat4(center, radius);
			c.ring.z = ringHalf;
			c.ring.w = static_cast<float>(mode);
			const XMFLOAT4& factor = part.material.GetBaseColorFactor();
			c.tint = XMFLOAT4(tint.x * factor.x, tint.y * factor.y, tint.z * factor.z, mirrored ? 1.0f : 0.0f);
			c.extra = XMFLOAT4(extra.x, extra.y, extra.z, base.extra.w);

			const size_t cbIndex = static_cast<size_t>(m_activeFrame) * kSkyBodyDrawsPerFrame + slot++;
			m_cbSkyBodies.Update(c, cbIndex);
			const Texture* baseTex = part.material.GetBaseColorTexture() ? part.material.GetBaseColorTexture() : &part.texture;
			cmd->SetPipelineState(m_skyBodyPso[pso].Get());
			cmd->SetGraphicsRootConstantBufferView(5, m_cbSkyBodies.GetGpuAddress(cbIndex));
			cmd->SetGraphicsRootDescriptorTable(3, GetMaterialTable(baseTex, secondTexture, nullptr, nullptr, nullptr, nullptr));
			part.mesh.Draw(cmd);
		};

	const XMFLOAT3 white(1.0f, 1.0f, 1.0f);
	const XMFLOAT3 none(0.0f, 0.0f, 0.0f);
	const Texture* ringTexture = nullptr;
	if (set.ring && !set.ring->GetMeshParts().empty())
	{
		const ModelData::MeshPart& ringPart = set.ring->GetMeshParts().front();
		ringTexture = ringPart.material.GetBaseColorTexture() ? ringPart.material.GetBaseColorTexture() : &ringPart.texture;
	}

	// 奥から順に。鏡の地面がある時は、上下を折り返した映り込みも同じ順で描く。
	const int passCount = (mirror > 0.001f) ? 2 : 1;
	for (int pass = 0; pass < passCount; ++pass)
	{
		const bool mirrored = (pass == 1);
		const SkyBodyPso solid = mirrored ? SkyBodyPso_AlphaCullFront : SkyBodyPso_AlphaCullBack;
		const SkyBodyPso additive = mirrored ? SkyBodyPso_AddCullFront : SkyBodyPso_AddCullBack;

		draw(set.farPlanet, farWorld, farC, cfg.farRadius, Mode_FarPlanet, solid, 0.0f, white, cfg.farColor, mirrored, nullptr);
		draw(set.planet, haloWorld, C, R * 1.35f, Mode_Halo, additive, 0.0f, white, none, mirrored, nullptr);
		if (moonBehind)
			draw(set.moon, moonWorld, moonCenter, moonRadius, Mode_Moon, solid, 0.0f, white, cfg.band0, mirrored, nullptr);
		draw(set.ring, ringWorld, C, R * cfg.ringOuter, Mode_Ring, SkyBodyPso_AlphaCullNone, -1.0f, white, none, mirrored, nullptr);
		draw(set.planet, planetWorld, C, R, Mode_GasGiant, solid, 0.0f, white, cfg.ringColor, mirrored, ringTexture);
		draw(set.ring, ringWorld, C, R * cfg.ringOuter, Mode_Ring, SkyBodyPso_AlphaCullNone, +1.0f, white, none, mirrored, nullptr);
		if (!moonBehind)
			draw(set.moon, moonWorld, moonCenter, moonRadius, Mode_Moon, solid, 0.0f, white, cfg.band0, mirrored, nullptr);

		// 小惑星。巨星の向きに垂直な面の上を、実時間でゆっくり巨星のまわりを回りながら転がる。
		XMVECTOR e1, e2;
		BuildTangentFrame(C, e1, e2);
		for (const SkyAsteroid& a : kSkyAsteroids)
		{
			const auto& model = m_skyAsteroidModels[std::clamp(a.shape, 0, kSkyAsteroidShapeCount - 1)];
			const float ang = a.angle + realTime * 0.0025f;
			const XMVECTOR center = XMVectorAdd(XMVectorAdd(C,
				XMVectorScale(XMVectorAdd(XMVectorScale(e1, std::cos(ang)), XMVectorScale(e2, std::sin(ang))), R * a.distance)),
				XMVectorScale(C, R * a.lift));
			const float radius = R * a.radius;
			const XMMATRIX world = XMMatrixScaling(radius, radius, radius)
				* XMMatrixRotationAxis(Normalize3(a.tumbleAxis), a.angle * 3.0f + realTime * a.tumbleSpeed)
				* XMMatrixTranslationFromVector(center);
			draw(model, world, center, radius, Mode_Asteroid, solid, 0.0f, white, none, mirrored, nullptr);
		}
	}
}
