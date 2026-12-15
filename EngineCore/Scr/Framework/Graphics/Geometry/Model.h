#include "Framework/Core/EngineCoreAPI.h"
// モデルデータ / モデルワーク管理。
#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>
#include <utility>
#include <algorithm>
#include <DirectXMath.h>

#include "Mesh.h"
#include "Material.h"

class ID3D12Device;
class ID3D12CommandQueue;

// =====================
// モデルの共有データ。
// =====================
class ModelGltfImporter;

class ENGINECORE_API ModelData
{
	// glTF からの読み込み手順 (Model.cpp)。読み込み中の内部データを直接組み立てる。
	friend class ModelGltfImporter;

public:
	struct Node
	{
		std::string               name;
		Transform                 localDefault;
		Transform                 local;
		DirectX::XMFLOAT4X4       world{};
		int                       parent = -1;
		std::vector<int>          children;
		int                       meshPartStart = -1;
		int                       meshPartCount = 0;
		int                       skinIndex = -1;
	};

	struct MeshPart
	{
		Mesh        mesh;
		Material    material;
		Texture     texture;
		Texture     normalTexture;
		Texture     heightTexture;
		Texture     metallicRoughnessTexture;
		Texture     occlusionTexture;
		Texture     emissiveTexture;

		// エディタ/ランタイム上書き用テクスチャは、モデル本来のテクスチャと分けて保持する。
		// Base/Normal/Height のクリアで、GPUがまだ参照しているglTF側テクスチャを壊さないため。
		Texture     baseOverrideTexture;
		Texture     normalOverrideTexture;
		Texture     heightOverrideTexture;

		int         nodeIndex = -1;
		bool        skinned = false;
		int         skinIndex = -1;

		MeshPart() = default;
		~MeshPart() = default;

		MeshPart(const MeshPart& other)
			: mesh(other.mesh)
			, material(other.material)
			, texture(other.texture)
			, normalTexture(other.normalTexture)
			, heightTexture(other.heightTexture)
			, metallicRoughnessTexture(other.metallicRoughnessTexture)
			, occlusionTexture(other.occlusionTexture)
			, emissiveTexture(other.emissiveTexture)
			, baseOverrideTexture(other.baseOverrideTexture)
			, normalOverrideTexture(other.normalOverrideTexture)
			, heightOverrideTexture(other.heightOverrideTexture)
			, nodeIndex(other.nodeIndex)
			, skinned(other.skinned)
			, skinIndex(other.skinIndex)
		{
			RebindMaterialTexturesFrom(other);
		}

		MeshPart& operator=(const MeshPart& other)
		{
			if (this != &other)
			{
				mesh = other.mesh;
				material = other.material;
				texture = other.texture;
				normalTexture = other.normalTexture;
				heightTexture = other.heightTexture;
				metallicRoughnessTexture = other.metallicRoughnessTexture;
				occlusionTexture = other.occlusionTexture;
				emissiveTexture = other.emissiveTexture;
				baseOverrideTexture = other.baseOverrideTexture;
				normalOverrideTexture = other.normalOverrideTexture;
				heightOverrideTexture = other.heightOverrideTexture;
				nodeIndex = other.nodeIndex;
				skinned = other.skinned;
				skinIndex = other.skinIndex;
				RebindMaterialTexturesFrom(other);
			}
			return *this;
		}

		MeshPart(MeshPart&& other) noexcept
			: mesh(std::move(other.mesh))
			, material(other.material)
			, texture(std::move(other.texture))
			, normalTexture(std::move(other.normalTexture))
			, heightTexture(std::move(other.heightTexture))
			, metallicRoughnessTexture(std::move(other.metallicRoughnessTexture))
			, occlusionTexture(std::move(other.occlusionTexture))
			, emissiveTexture(std::move(other.emissiveTexture))
			, baseOverrideTexture(std::move(other.baseOverrideTexture))
			, normalOverrideTexture(std::move(other.normalOverrideTexture))
			, heightOverrideTexture(std::move(other.heightOverrideTexture))
			, nodeIndex(other.nodeIndex)
			, skinned(other.skinned)
			, skinIndex(other.skinIndex)
		{
			RebindMaterialTexturesFrom(other);
			other.material.SetBaseColorTexture(nullptr);
			other.material.SetNormalTexture(nullptr);
			other.material.SetHeightTexture(nullptr);
			other.material.SetMetallicRoughnessTexture(nullptr);
			other.material.SetOcclusionTexture(nullptr);
			other.material.SetEmissiveTexture(nullptr);
		}

		MeshPart& operator=(MeshPart&& other) noexcept
		{
			if (this != &other)
			{
				mesh = std::move(other.mesh);
				material = other.material;
				texture = std::move(other.texture);
				normalTexture = std::move(other.normalTexture);
				heightTexture = std::move(other.heightTexture);
				metallicRoughnessTexture = std::move(other.metallicRoughnessTexture);
				occlusionTexture = std::move(other.occlusionTexture);
				emissiveTexture = std::move(other.emissiveTexture);
				baseOverrideTexture = std::move(other.baseOverrideTexture);
				normalOverrideTexture = std::move(other.normalOverrideTexture);
				heightOverrideTexture = std::move(other.heightOverrideTexture);
				nodeIndex = other.nodeIndex;
				skinned = other.skinned;
				skinIndex = other.skinIndex;
				RebindMaterialTexturesFrom(other);
				other.material.SetBaseColorTexture(nullptr);
				other.material.SetNormalTexture(nullptr);
				other.material.SetHeightTexture(nullptr);
				other.material.SetMetallicRoughnessTexture(nullptr);
				other.material.SetOcclusionTexture(nullptr);
				other.material.SetEmissiveTexture(nullptr);
			}
			return *this;
		}

	private:
		void RebindMaterialTexturesFrom(const MeshPart& other)
		{
			if (other.material.GetBaseColorTexture() == &other.texture)
			{
				material.SetBaseColorTexture(&texture);
			}
			else if (other.material.GetBaseColorTexture() == &other.baseOverrideTexture)
			{
				material.SetBaseColorTexture(&baseOverrideTexture);
			}
			else
			{
				material.SetBaseColorTexture(other.material.GetBaseColorTexture());
			}

			if (other.material.GetNormalTexture() == &other.normalTexture)
			{
				material.SetNormalTexture(&normalTexture);
			}
			else if (other.material.GetNormalTexture() == &other.normalOverrideTexture)
			{
				material.SetNormalTexture(&normalOverrideTexture);
			}
			else
			{
				material.SetNormalTexture(other.material.GetNormalTexture());
			}

			if (other.material.GetHeightTexture() == &other.heightTexture)
			{
				material.SetHeightTexture(&heightTexture);
			}
			else if (other.material.GetHeightTexture() == &other.heightOverrideTexture)
			{
				material.SetHeightTexture(&heightOverrideTexture);
			}
			else
			{
				material.SetHeightTexture(other.material.GetHeightTexture());
			}

			if (other.material.GetMetallicRoughnessTexture() == &other.metallicRoughnessTexture)
			{
				material.SetMetallicRoughnessTexture(&metallicRoughnessTexture);
			}
			else
			{
				material.SetMetallicRoughnessTexture(other.material.GetMetallicRoughnessTexture());
			}

			if (other.material.GetOcclusionTexture() == &other.occlusionTexture)
			{
				material.SetOcclusionTexture(&occlusionTexture);
			}
			else
			{
				material.SetOcclusionTexture(other.material.GetOcclusionTexture());
			}

			if (other.material.GetEmissiveTexture() == &other.emissiveTexture)
			{
				material.SetEmissiveTexture(&emissiveTexture);
			}
			else
			{
				material.SetEmissiveTexture(other.material.GetEmissiveTexture());
			}
		}
	};

	struct Skin
	{
		struct Joint { int nodeIndex = -1; DirectX::XMFLOAT4X4 inverseBind{}; };
		int                 skeletonRoot = -1;
		std::vector<Joint>  joints;
		size_t              jointOffset = 0; // モデル情報。
	};

	struct AnimTrack
	{
		std::vector<float>               timesT;
		std::vector<DirectX::XMFLOAT3>   valuesT;
		std::vector<float>               timesR;
		std::vector<DirectX::XMFLOAT4>   valuesR;
		std::vector<float>               timesS;
		std::vector<DirectX::XMFLOAT3>   valuesS;
	};

	struct AnimationClip
	{
		std::string name;
		std::unordered_map<int, AnimTrack> tracks;
		float duration = 0.0f;
	};

	struct AnimationImportOptions
	{
		// true: モデル内の既存Animationを消して、外部Animation Setだけにする。
		bool replaceExisting = true;
		bool includeTranslation = true;
		bool includeRotation = true;
		bool includeScale = false;
		// falseならrootボーンの平行移動を除去し、ECS/物理側の移動を優先する。
		bool keepRootMotion = false;
		// "Rig_Medium|Walking_A Retarget" -> "Walking_A" のように扱いやすくする。
		bool simplifyClipNames = true;
		// 同名Clipがある場合は古いClipを置き換える。
		bool overwriteDuplicateNames = true;
		// target/sourceの既定ボーン長比から、cm/mなどの単位差を自動補正する。
		bool autoTranslationScale = true;
		// 自動補正後へ掛ける追加倍率。autoTranslationScale=falseなら絶対倍率。
		float translationScale = 1.0f;
	};

	struct AnimationImportReport
	{
		int sourceClipCount = 0;
		int importedClipCount = 0;
		int replacedClipCount = 0;
		int skippedClipCount = 0;
		int sourceAnimatedNodeCount = 0;
		int matchedAnimatedNodeCount = 0;
		int missingAnimatedNodeCount = 0;
		float appliedTranslationScale = 1.0f;
		std::vector<std::string> missingNodeNames;
		std::string warning;
		std::string error;
	};

public:
	ModelData() = default;
	~ModelData() = default;
	ModelData(const ModelData&) = default;
	ModelData& operator=(const ModelData&) = default;
	ModelData(ModelData&&) noexcept = default;
	ModelData& operator=(ModelData&&) noexcept = default;

	// Animationを直後にreplaceするimport経路では、100本以上あるclip/trackを
	// cloneしてすぐ捨てる必要がない。Mesh CPU geometryはMesh側でCOW共有される。
	ModelData(const ModelData& other, bool copyAnimations)
		: m_boundsCenter(other.m_boundsCenter)
		, m_boundsRadius(other.m_boundsRadius)
		, m_boundsExtents(other.m_boundsExtents)
		, m_hasBounds(other.m_hasBounds)
		, m_path(other.m_path)
		, m_nodes(other.m_nodes)
		, m_meshParts(other.m_meshParts)
		, m_skins(other.m_skins)
		, m_animations(copyAnimations ? other.m_animations : std::vector<AnimationClip>{})
		, m_hasSkinned(other.m_hasSkinned)
		, m_receiveShadowStrength(other.m_receiveShadowStrength)
		, m_receiveShadowSoftness(other.m_receiveShadowSoftness)
	{}

	bool LoadFromGltf(ID3D12Device* dev,
		ID3D12CommandQueue* queue,
		const std::string& pathUtf8);

	bool LoadFromGltf(const std::string& pathUtf8);

	// Cold-start用: GPUへ触れず、コンパイル済みCPUモデルキャッシュだけを先読みする。
	// Visual Studio再起動後でもtinygltf/accessor/tangent再構築を避けるためのwarmup経路。
	static bool PrimePersistentCpuCache(const std::string& pathUtf8);

	// 外部glTF/glbからAnimationだけを読み込み、現在のモデルのNode名へ再マッピングする。
	// Mesh/Material/Skinは変更しないため、同一規格の人型モデル間でMotionを共有できる。
	bool ImportAnimationsFromGltf(const std::string& pathUtf8,
		const AnimationImportOptions& options,
		AnimationImportReport* report = nullptr);

	const std::vector<Node>& GetNodes()      const { return m_nodes; }
	const std::vector<MeshPart>& GetMeshParts()  const { return m_meshParts; }
	std::vector<MeshPart>& GetMeshPartsMutable() { return m_meshParts; }
	const std::vector<Skin>& GetSkins()      const { return m_skins; }
	const std::vector<AnimationClip>& GetAnimations() const { return m_animations; }



	// -----------------------------
	void SetReceiveShadowStrength(float s) { m_receiveShadowStrength = s; }
	void SetReceiveShadowSoftness(float s) { m_receiveShadowSoftness = s; }
	float GetReceiveShadowStrength() const { return m_receiveShadowStrength; }
	float GetReceiveShadowSoftness() const { return m_receiveShadowSoftness; }
	bool HasSkinnedMesh() const { return m_hasSkinned; }
	const std::string& GetSourcePath() const { return m_path; }

	bool HasBounds() const { return m_hasBounds; }
	const DirectX::XMFLOAT3& GetBoundsCenter() const { return m_boundsCenter; }
	float GetBoundsRadius() const { return m_boundsRadius; }
	// ローカルAABBの半サイズ。境界球だと細長いモデルに対して大きすぎるため、
	// 鎖のボックスのように形へぴったり合わせたい用途はこちらを使う。
	const DirectX::XMFLOAT3& GetBoundsExtents() const { return m_boundsExtents; }

private:
	// 読み込み済みの内容 (ノード・パーツ・スキン・アニメーション・境界) を空にする。
	void ResetLoadedState();

	DirectX::XMFLOAT3 m_boundsCenter{ 0.0f, 0.0f, 0.0f };
	float             m_boundsRadius = 0.0f;
	// ローカルAABBの半サイズ。読み込み時に計算済みのAABBをそのまま残したもの。
	DirectX::XMFLOAT3 m_boundsExtents{ 0.0f, 0.0f, 0.0f };
	bool              m_hasBounds = false;

	std::string                 m_path;
	std::vector<Node>           m_nodes;
	std::vector<MeshPart>       m_meshParts;
	std::vector<Skin>           m_skins;
	std::vector<AnimationClip>  m_animations;
	bool                        m_hasSkinned = false;


	float					m_receiveShadowStrength = 1.0f;
	float					m_receiveShadowSoftness = 1.0f;
	friend class ENGINECORE_API ModelWork;
};

// =====================
// =====================
class ENGINECORE_API ModelWork
{
public:
	// 基礎の移動モーションへ、攻撃・照準・被弾などをボーン単位で重ねるための1レイヤー。
	// rootBoneNamesが空の場合は全身、指定した場合はそのボーンと子孫だけへ適用する。
	struct AnimationLayerDesc
	{
		int animationIndex = -1;
		bool loop = false;
		float startTime = 0.0f;
		float speed = 1.0f;
		float weight = 1.0f;
		float blendInSeconds = 0.08f;
		float blendOutSeconds = 0.15f;
		std::vector<std::string> rootBoneNames;
		// 選択したボーンと子孫は常に100%適用する。
		// この値は境界より上の親ボーンへ、ごく弱く姿勢を逃がす階層数。
		// spine_01開始では1～2程度にすると、手の位置を崩さず腰との境界だけ滑らかになる。
		int maskFeatherDepth = 1;
		// 上半身攻撃では回転だけを重ねるのが最も安定する。
		// Translation/Scaleは必要なモーションだけ明示的に有効化する。
		bool blendTranslation = false;
		bool blendRotation = true;
		bool blendScale = false;
		// Layer開始ボーンより上で省かれた親ボーンの回転差を、開始ボーンへ移す。
		// 弓・銃の全身モーションを上半身だけへ重ねる際、腰回転を捨てて
		// 顔・胸・両手の向きがずれる問題を防ぐ。脚のLocal Poseは基礎移動のまま残る。
		bool transferMaskedParentRotation = false;
		float transferMaskedParentRotationWeight = 1.0f;

		// 非Loopの構えモーションなどを、最後のフレームで保持する。
		// falseの場合は従来通り、再生終了時にLayerを自動解除する。
		bool holdLastFrame = false;
	};

	ModelWork() = default;
	explicit ModelWork(const std::shared_ptr<ModelData>& data) { SetModelData(data); }

	void SetModelData(const std::shared_ptr<ModelData>& data);

	void Update(float deltaTime);

	int  FindAnimation(const std::string& name) const;
	void PlayAnimation(int index, bool loop = true, float startTime = 0.0f);
	void PlayAnimationCrossFade(int index, bool loop = true, float startTime = 0.0f, float blendSeconds = 0.15f);
	void StopAnimation();
	void SetAnimationSpeed(float speed);

	// 基礎Animationを置き換えず、指定ボーンだけへ別Animationを重ねる。
	bool PlayAnimationLayer(const AnimationLayerDesc& desc);
	void StopAnimationLayer(float blendOutSeconds = -1.0f);
	bool IsAnimationLayerActive() const { return m_layerActive; }
	int GetAnimationLayerIndex() const { return m_layerAnimationIndex; }
	float GetAnimationLayerTime() const { return m_layerTime; }
	float GetAnimationLayerWeight() const { return m_layerCurrentWeight; }
	bool IsAnimationLayerFinished() const;

	// ADSの上下照準を、Capsule/Root Transformを傾けずOverlay開始ボーンへ加える。
	// 通常はspine_01へ適用され、胸・首・腕だけがカメラPitchへ追従する。
	void SetAnimationLayerRootPitchOffset(float pitchRadians, float weight = 1.0f);
	float GetAnimationLayerRootPitchOffset() const { return m_layerRootPitchOffsetRadians; }

	bool IsAnimationBlending() const { return m_blendActive; }
	float GetAnimationBlendAlpha() const
	{
		return (m_blendActive && m_blendDuration > 0.0001f)
			? (std::min)(1.0f, (std::max)(0.0f, m_blendElapsed / m_blendDuration))
			: 1.0f;
	}
	float GetAnimationSpeed() const { return m_animSpeed; }
	void SetAnimationLoop(bool loop) { m_animLoop = loop; }
	int GetCurrentAnimationIndex() const { return m_currentAnim; }
	bool IsAnimationPlaying() const { return m_currentAnim >= 0; }
	float GetAnimationTime() const { return m_animTime; }
	bool IsCurrentAnimationLooping() const { return m_animLoop; }
	float GetCurrentAnimationDuration() const
	{
		if (!m_spData || m_currentAnim < 0 || m_currentAnim >= static_cast<int>(m_spData->m_animations.size())) return 0.0f;
		return m_spData->m_animations[static_cast<size_t>(m_currentAnim)].duration;
	}
	bool IsCurrentAnimationFinished() const
	{
		const float duration = GetCurrentAnimationDuration();
		return m_currentAnim >= 0 && !m_animLoop && duration > 0.0f && m_animTime >= duration - 0.0001f;
	}

	void SetRootTransform(const DirectX::XMFLOAT4X4& world);
	const DirectX::XMFLOAT4X4& GetRootTransform() const { return m_rootWorld; }

	void EnableFallbackTexture(bool enable) { m_enableFallbackTexture = enable; }
	bool IsFallbackTextureEnabled() const { return m_enableFallbackTexture; }

	// StandardShader から参照するインターフェース。
	const std::vector<ModelData::MeshPart>& GetMeshParts() const
	{
		static const std::vector<ModelData::MeshPart> s_empty;
		return m_spData ? m_spData->m_meshParts : s_empty;
	}
	const std::vector<DirectX::XMFLOAT4X4>& GetMeshWorlds() const
	{
		return m_meshWorlds;
	}
	bool HasSkinnedMesh() const { return m_spData && m_spData->m_hasSkinned; }
	const std::shared_ptr<ModelData>& GetData() const { return m_spData; }

	const std::vector<DirectX::XMFLOAT4X4>& GetSkinMatrices() const
	{
		return m_skinMatrices;
	}

	int FindNode(const std::string& name) const
	{
		if (!m_spData) return -1;
		const auto& nodes = m_spData->m_nodes;
		for (size_t i = 0; i < nodes.size(); ++i)
		{
			if (nodes[i].name == name) return (int)i;
		}
		return -1;
	}

	DirectX::XMFLOAT4X4 GetNodeWorld(int nodeIdx) const
	{
		if (nodeIdx < 0 || nodeIdx >= (int)m_nodeWorld.size())
		{
			DirectX::XMFLOAT4X4 id;
			DirectX::XMStoreFloat4x4(&id, DirectX::XMMatrixIdentity());
			return id;
		}
		return m_nodeWorld[nodeIdx];
	}

	void LoadModel(const std::string& pathUtf8)
	{
		auto data = std::make_shared<ModelData>();
		if (data->LoadFromGltf(pathUtf8))
		{
			SetModelData(data);
			m_prevMeshWorlds = m_meshWorlds;
			m_prevSkinMatrices = m_skinMatrices;
			m_hasPrevPose = true;
		}
	}
	void LoadModel_Asset(const std::string& assetPathUtf8)
	{
		auto data = AssetsDX12::Instance().LoadModel(assetPathUtf8);
		if (data)
		{
			SetModelData(data);
			m_prevMeshWorlds = m_meshWorlds;
			m_prevSkinMatrices = m_skinMatrices;
			m_hasPrevPose = true;
		}
	}

	const std::vector<DirectX::XMFLOAT4X4>& GetPrevMeshWorlds() const { return m_prevMeshWorlds; }
	const std::vector<DirectX::XMFLOAT4X4>& GetPrevSkinMatrices() const { return m_prevSkinMatrices; }

private:
	void EvaluateAnimation(float time);
	void ApplyAnimationLayer();
	void BlendLayerPoseIntoNodes(const std::vector<Transform>& pose, const std::vector<DirectX::XMFLOAT4>& rotations,
		const std::vector<float>& maskWeights, float globalWeight, bool blendTranslation, bool blendRotation, bool blendScale);
	void ApplyLayerRootPitchOffset();
	bool BuildAnimationLayerMask(const std::vector<std::string>& rootBoneNames, int featherDepth);
	void BuildParentRotationTransferredPose(const std::vector<DirectX::XMFLOAT4>& sourceRotations,
		const std::vector<int>& rootBoneIndices, float transferWeight,
		std::vector<DirectX::XMFLOAT4>& outRotations) const;
	void ClearAnimationLayer();
	void EvaluateAnimationClipPose(int clipIndex, float time, bool loop,
		std::vector<Transform>& outLocal,
		std::vector<DirectX::XMFLOAT4>& outRotQ) const;
	float NormalizeAnimationTime(int clipIndex, float time, bool loop) const;
	void CalcNodeMatrices();
	void CalcSkinMatrices();

	std::shared_ptr<ModelData>        m_spData;

	// 実行時ノード状態。
	std::vector<Transform>            m_nodeLocal;
	std::vector<DirectX::XMFLOAT4X4>  m_nodeWorld;

	std::vector<DirectX::XMFLOAT4>    m_nodeRotQ;

	std::vector<DirectX::XMFLOAT4X4>  m_meshWorlds;

	// スキン行列。
	std::vector<DirectX::XMFLOAT4X4>  m_skinMatrices;

	int   m_currentAnim = -1;
	float m_animTime = 0.0f;
	float m_animSpeed = 1.0f;
	bool  m_animLoop = true;

	// モーション切り替え用クロスフェード。
	// 現在のアニメーションを新しいアニメーションへ切り替える時、
	// 前のポーズと次のポーズを短時間だけ補間して、つなぎ目のガクつきを抑える。
	bool  m_blendActive = false;
	int   m_blendFromAnim = -1;
	float m_blendFromTime = 0.0f;
	float m_blendFromSpeed = 1.0f;
	bool  m_blendFromLoop = true;
	float m_blendElapsed = 0.0f;
	float m_blendDuration = 0.0f;

	std::vector<Transform>           m_blendPoseA;
	std::vector<Transform>           m_blendPoseB;
	std::vector<DirectX::XMFLOAT4>   m_blendRotA;
	std::vector<DirectX::XMFLOAT4>   m_blendRotB;

	// ボーンマスク付きOverlay Animation。移動/待機の基礎Poseとは独立して進行する。
	bool  m_layerActive = false;
	bool  m_layerStopping = false;
	int   m_layerAnimationIndex = -1;
	float m_layerTime = 0.0f;
	float m_layerSpeed = 1.0f;
	float m_layerTargetWeight = 1.0f;
	float m_layerCurrentWeight = 0.0f;
	float m_layerElapsed = 0.0f;
	float m_layerStopElapsed = 0.0f;
	float m_layerBlendInSeconds = 0.08f;
	float m_layerBlendOutSeconds = 0.15f;
	bool  m_layerLoop = false;
	bool  m_layerHoldLastFrame = false;
	bool  m_layerBlendTranslation = false;
	bool  m_layerBlendRotation = true;
	bool  m_layerBlendScale = false;
	bool  m_layerTransferMaskedParentRotation = false;
	float m_layerTransferMaskedParentRotationWeight = 1.0f;
	// RuntimeのADS上下追従。Root Transformは直立のまま、Layer開始ボーンだけを曲げる。
	float m_layerRootPitchOffsetRadians = 0.0f;
	float m_layerRootPitchOffsetWeight = 1.0f;
	std::vector<int>                m_layerRootBoneIndices;
	std::vector<float>              m_layerBoneWeights;
	std::vector<Transform>          m_layerPose;
	std::vector<DirectX::XMFLOAT4>  m_layerRotQ;
	std::vector<DirectX::XMFLOAT4>  m_layerCorrectedRotQ;

	// Overlay同士を切り替える時の短いクロスフェード。
	// ADS構え -> 射撃、射撃 -> ADS構えで一度Idleへ戻るような腕の跳ねを防ぐ。
	bool                           m_layerTransitionActive = false;
	float                          m_layerTransitionFromWeight = 0.0f;
	bool                           m_layerTransitionBlendTranslation = false;
	bool                           m_layerTransitionBlendRotation = true;
	bool                           m_layerTransitionBlendScale = false;
	bool                           m_layerTransitionTransferMaskedParentRotation = false;
	float                          m_layerTransitionTransferMaskedParentRotationWeight = 1.0f;
	std::vector<int>               m_layerTransitionRootBoneIndices;
	std::vector<float>             m_layerTransitionBoneWeights;
	std::vector<Transform>         m_layerTransitionPose;
	std::vector<DirectX::XMFLOAT4> m_layerTransitionRotQ;
	std::vector<DirectX::XMFLOAT4> m_layerTransitionCorrectedRotQ;

	DirectX::XMFLOAT4X4 m_rootWorld{};
	bool                m_enableFallbackTexture = false;

	std::vector<DirectX::XMFLOAT4X4> m_prevMeshWorlds;
	std::vector<DirectX::XMFLOAT4X4> m_prevSkinMatrices;
	bool m_hasPrevPose = false;


};
