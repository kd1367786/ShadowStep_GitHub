#pragma once

#include <memory>
#include <mutex>
#include <array>
#include <variant>
#include <vector>
#include <unordered_map>
#include <filesystem>
#include <initializer_list>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <DirectXMath.h>

#include <imgui.h>
#include <imgui_stdlib.h>
#include <magic_enum.hpp>

#include "Framework/Core/AssetsDX12.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/Shader/ShaderManager.h"
#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

#include "Framework/Graphics/Geometry/Model.h"
#include "Framework/Graphics/Resources/Texture.h"
#include "Framework/Graphics/Device/Dx12Device.h"

namespace ECS
{
	struct cmp_ModelRenderer : public IComponent
	{
		using ModelHandle = std::variant<std::monostate, std::shared_ptr<ModelWork>, std::shared_ptr<ModelData>>;

		struct PartMaterialOverride
		{
			std::string baseColorTexturePath;
			std::string normalTexturePath;
			std::string heightTexturePath;

			// 旧保存データ互換用のまとめフラグ。
			// 現在のエディタでは Surface / POM / Detail UV を個別に管理し、
			// 片方の設定変更で別の項目が誤って有効にならないようにする。
			bool  overrideMaterialSettings = false;
			bool  overrideSurfaceSettings = false;
			bool  overridePomSettings = false;
			bool  overrideDetailUvSettings = false;
			bool  overrideTextureRegionSettings = false;

			// 画像アトラス / 切り出し用の使用範囲。0..1 のUV範囲で指定する。
			DirectX::XMFLOAT2 textureUvMin{ 0.0f, 0.0f };
			DirectX::XMFLOAT2 textureUvMax{ 1.0f, 1.0f };
			// 貼り付け画像の向き補正。横向き/上下左右反転した画像をモデル側で直せるようにする。
			float textureUvRotationDegrees = 0.0f;
			bool  textureFlipX = false;
			bool  textureFlipY = false;
			// 小さい画像をモデル上でタイル状に繰り返す。Base/Normal/Height/POM/PBR mapで共通。
			bool  textureRepeatEnabled = false;
			int   textureRepeatX = 1;
			int   textureRepeatY = 1;
			// ベース画像だけの明るさ倍率。モデル全体のTintとは分けて扱う。
			float baseTextureBrightness = 1.0f;
			// Texture差し替え時にモデル由来の色Tintを無効化し、画像本来のRGBを使う。
			bool  forceWhiteBaseColor = false;

			// 表面の見た目に関する設定
			DirectX::XMFLOAT4 baseColorFactor{ 1.0f, 1.0f, 1.0f, 1.0f };
			float metallic = 0.0f;
			float roughness = 1.0f;
			float ior = 1.5f;
			float specularStrength = 1.0f;
			float aoStrength = 1.0f;
			float clearcoat = 0.0f;
			float transmission = 0.0f;
			DirectX::XMFLOAT3 emissiveColor{ 0.0f, 0.0f, 0.0f };
			float emissiveIntensity = 1.0f;
			int shadingModel = static_cast<int>(Material::ShadingModel::Inherit);
			// 半透明として描く。ONにするとベース画像のアルファがそのまま濃さになる。
			// 先端へ向かってアルファが落ちる画像を貼れば、そのまま先端フェードになる。
			// 実際の描画は不透明パスのままで、アルファに応じてディザで画素を間引く。
			bool  transparent = false;

			// 軸フェード。指定した軸に沿ってアルファを落とす。
			// 0=無効 / 1=ローカルX / 2=ローカルY / 3=ローカルZ / 4=ワールドY / 5=カメラ距離。
			// 地形ブロックの側面を下ほど薄く、エフェクトの先端を薄く、遠景を距離で薄く、
			// といった用途をこれ1つで賄う。不透明パスのままディザで間引くので、
			// 深度も裏面カリングも通常どおりのまま、どのシェーディングでも効く。
			int   axisFadeMode = 0;
			float axisFadeStart = 0.0f;   // この位置で不透明。
			float axisFadeEnd = -1.0f;    // この位置で最も薄い。
			float axisFadeCurve = 1.0f;   // 1で線形。大きいほど終了側に薄い部分が長く残る。
			float axisFadeMinAlpha = 0.0f;

			// 法線 / POM / 詳細UVに関する設定
			bool  enablePOM = false;
			float pomHeightScale = 0.015f;
			float pomMinLayers = 8.0f;
			float pomMaxLayers = 24.0f;
			float pomMaxTexCoordOffset = 0.01f;
			float normalStrength = 1.0f;
			int   detailUvMapMode = 0;
			bool  detailUvClampToEdge = false;
			DirectX::XMFLOAT2 detailUvScale{ 1.0f, 1.0f };
			DirectX::XMFLOAT2 detailUvOffset{ 0.0f, 0.0f };
			DirectX::XMFLOAT2 detailUvScrollSpeed{ 0.0f, 0.0f };
		};

		struct MotionCue
		{
			std::string name = "NewMotionCue";
			std::string motionName;
			int motionIndex = -1;
			bool enabled = true;
			bool loop = true;
			bool restart = true;
			float startTime = 0.0f;
			float speed = 1.0f;
			float blendSeconds = 0.15f;
			float cooldownSeconds = 0.0f;
			// 攻撃/回避/被弾などのCue中は自動Idle/Walk/Runへ戻されないようにする。
			bool blockAutoMotion = true;
			// 非Loop Cue完了後、自動移動Motionへ戻す。falseなら最終Poseを維持する。
			bool returnToAutoMotion = true;

			// Runtime only. 保存しない。
			bool requestPlay = false;
			bool requestStop = false;
			float runtimeCooldown = 0.0f;
		};

		enum class AutoMotionState : int
		{
			None = 0,
			Idle,
			Walk,
			Run,
			Jump,
			Fall,
			Land
		};

		struct AutoMotionSlot
		{
			std::string motionName;
			int motionIndex = -1;
			bool loop = true;
			float speed = 1.0f;
			float blendSeconds = 0.15f;
		};

		cmp_ModelRenderer() = default;

		cmp_ModelRenderer(const std::shared_ptr<ModelWork>& m,
			DirectX::XMFLOAT4 c = { 1,1,1,1 },
			DrawPhase3D phases = static_cast<DrawPhase3D>(DrawPhase3D::None))
			: model(m), color(c), drawPhase(phases) {
		}

		cmp_ModelRenderer(const std::shared_ptr<ModelData>& m,
			DirectX::XMFLOAT4 c = { 1,1,1,1 },
			DrawPhase3D phases = static_cast<DrawPhase3D>(DrawPhase3D::None))
			: model(m), color(c), drawPhase(phases) {
		}

		std::string path; // UTF-8パス。LOD0のモデル。
		ModelHandle model{};

		// モデル切替LOD。LOD0は既存のpath/modelを使い、LOD1/LOD2だけ追加モデルを持つ。
		// 選ばれたLODのModelData/ModelWorkをそのままStandardShaderへ渡すため、
		// 各LODモデルも通常のLoadModel経路でmeshlet化され、Mesh ShaderのDispatchMesh対象になる。
		bool enableModelLod = false;
		int  forcedLod = -1; // -1 = Auto, 0..2 = Forced。
		float lod1Distance = 25.0f;
		float lod2Distance = 60.0f;
		float lodHysteresis = 4.0f;

		// 同一モデル内のmeshlet階層LOD。別LODモデルを用意しなくても、
		// MeshがCPU生成したLOD0/1/2 meshlet範囲だけを切り替えてDispatchMeshする。
		bool enableMeshletHierarchyLod = true;
		int  forcedMeshletLod = -1; // -1 = Auto, 0..2 = Forced。
		float meshletLod1Distance = 35.0f;
		float meshletLod2Distance = 80.0f;
		float meshletLodHysteresis = 6.0f;
		float shadowLodBias = 0.0f;
		bool enableLodDebugTint = false;
		std::string lod1Path;
		std::string lod2Path;
		ModelHandle lod1Model{};
		ModelHandle lod2Model{};
		int m_runtimeSelectedLod = 0;
		int m_runtimeRequestedLod = 0;
		int m_runtimeDrawLod = 0;
		int m_runtimeMeshletLod = 0;
		int m_runtimeRequestedMeshletLod = 0;
		float m_runtimeLodCameraDistance = 0.0f;
		bool m_runtimeLodFallback = false;
		std::string m_runtimeLodMessage = "LOD disabled";

		DirectX::XMFLOAT4 color{ 1, 1, 1, 1 };

		// Animation / Physics から独立した描画専用の浮遊。
		// Transform本体は動かさないため、Collider・開始位置・親子Transformへ影響しない。
		// 半透明化は行わず、通常のOpaque描画・Shadow・DXRをそのまま使用する。
		bool ambientVisualEnabled = false;
		bool ambientFloatEnabled = true;
		DirectX::XMFLOAT3 ambientFloatAmplitude{ 0.025f, 0.12f, 0.025f };
		float ambientFloatFrequencyHz = 0.28f;
		float ambientFloatPhaseRadians = 0.0f;
		// Runtime only. ModelAnimatorが1フレームに1回だけ進め、描画Pass間で位相を共有する。
		// prevも保持し、描画専用の浮遊にも正しいMotion Vectorを出す。
		float m_ambientVisualTimeSeconds = 0.0f;
		float m_ambientVisualPrevTimeSeconds = 0.0f;
		// Runtime only. 姿勢保持中（空中など）にアンビエント揺れが物理的な上下移動へ足されないためのブレンド値。
		float m_ambientVisualGroundBlend = 1.0f;
		float m_ambientVisualPrevGroundBlend = 1.0f;
		// Runtime only. 見た目だけの伸び縮み・傾き（外部の演出Systemが書く）。
		// ワールドの向きの回転+拡縮で、モデルの原点（足元）を中心に掛ける。平行移動は入れない。
		// Transform本体は動かさないので、当たり判定・カメラの追従には影響しない。
		bool m_runtimeVisualPoseActive = false;
		Math::Matrix m_runtimeVisualPose = Math::Matrix::Identity;
		Math::Matrix m_runtimeVisualPrevPose = Math::Matrix::Identity;

		DrawPhase3D drawPhase = static_cast<DrawPhase3D>(DrawPhase3D::None);

		// Shadow bit in drawPhase controls whether this model CASTS a shadow.
		// Receiving is independent: a decorative/no-shadow wall can now opt out of
		// CSM/contact/local-light shadows without changing its normal Lit draw.
		bool receiveShadow = true;
		// キャラクターとして照らす（Inspector 表示名）。DeferredLighting_PS.hlsl がこの目印のピクセルだけに
		// カメラ側からの均一なキャラクター用ライトを足し、影の境界線（青い線）も描かない。床には光が漏れない。
		// 影の受け方そのもの（暗くなる量）はほぼ変わらない（描画時の受影強度を 1.0 → kShadowOutlineExemptReceive にして目印にする）。
		bool suppressShadowOutline = false;
		bool enabled = true;

		// エディタ専用状態（保存しない）
		bool m_editorLastLoadFailed = false;
		bool m_editorLastTextureLoadFailed = false;

		// アニメーション編集用状態
		int  m_editorSelectedAnimationIndex = -1;
		bool m_editorAnimationLoop = true;
		bool m_editorAutoPlayOnSelect = true;
		float m_editorMotionBlendSeconds = 0.15f;
		std::vector<MotionCue> motionCues;

		// 外部Animation Set。モデル本体とは別のglTF/glbから、ボーン名でMotionだけを取り込む。
		std::string animationSourcePath;
		bool animationSourceReplaceExisting = true;
		bool animationSourceIncludeTranslation = true;
		bool animationSourceIncludeScale = false;
		bool animationSourceKeepRootMotion = false;
		bool animationSourceSimplifyNames = true;
		bool animationSourceAutoTranslationScale = true;
		float animationSourceTranslationScale = 1.0f;

		// 移動量からIdle/Walk/Run/Jump/Fall/Landを自動切替する汎用State Machine。
		bool autoMotionEnabled = false;
		float autoMotionWalkThreshold = 0.15f;
		float autoMotionRunThreshold = 3.5f;
		float autoMotionJumpThreshold = 0.8f;
		float autoMotionFallThreshold = 0.8f;
		float autoMotionLandThreshold = 0.18f;
		float autoMotionVelocitySmoothing = 12.0f;
		AutoMotionSlot autoMotionIdle{};
		AutoMotionSlot autoMotionWalk{};
		AutoMotionSlot autoMotionRun{};
		AutoMotionSlot autoMotionJump{ "", -1, false, 1.0f, 0.12f };
		AutoMotionSlot autoMotionFall{ "", -1, true, 1.0f, 0.12f };
		AutoMotionSlot autoMotionLand{ "", -1, false, 1.0f, 0.10f };

		// Runtime only. 保存しない。
		bool requestStopAllMotions = false;
		ModelData::AnimationImportReport m_animationImportReport{};
		bool m_animationSourceLoaded = false;
		bool m_autoMotionHasPreviousPosition = false;
		DirectX::XMFLOAT3 m_autoMotionPreviousPosition{ 0.0f, 0.0f, 0.0f };
		float m_autoMotionHorizontalSpeed = 0.0f;
		float m_autoMotionVerticalSpeed = 0.0f;
		int m_autoMotionAirPhase = 0; // 0=ground, 1=rising, 2=falling
		AutoMotionState m_autoMotionCurrentState = AutoMotionState::None;
		bool m_autoMotionOverrideActive = false;
		bool m_autoMotionOverrideLoop = false;
		bool m_autoMotionOverrideReturn = true;
		int m_autoMotionOverrideAnimationIndex = -1;

		void UpdateAmbientVisualTime(float dt) noexcept
		{
			m_ambientVisualPrevTimeSeconds = m_ambientVisualTimeSeconds;
			if (!ambientVisualEnabled || !std::isfinite(dt) || dt <= 0.0f) return;
			m_ambientVisualTimeSeconds += (std::min)(dt, 0.10f);
			if (m_ambientVisualTimeSeconds > 4096.0f)
			{
				m_ambientVisualTimeSeconds = std::fmod(m_ambientVisualTimeSeconds, 4096.0f);
				m_ambientVisualPrevTimeSeconds = m_ambientVisualTimeSeconds;
			}
		}

		void FreezeAmbientVisualForHeldPose(float dt) noexcept
		{
			(void)dt;
			// 姿勢保持中（空中など）は、アンビエント揺れを保持開始時の位相/オフセットのまま止める。
			// オフセットが一定なので見た目の速度・加速度を生まず、Y の変化は Transform だけから来る。
			// （保持開始フレームでブレンドを 0 に落とすと、一度に大きく沈んで見えるため。）
			m_ambientVisualPrevTimeSeconds = m_ambientVisualTimeSeconds;
			m_ambientVisualPrevGroundBlend = m_ambientVisualGroundBlend;
		}

		void UpdateAmbientVisualGroundBlend(float target, float dt) noexcept
		{
			m_ambientVisualPrevGroundBlend = m_ambientVisualGroundBlend;
			target = std::clamp(std::isfinite(target) ? target : 1.0f, 0.0f, 1.0f);
			if (!std::isfinite(dt) || dt <= 0.0f) return;
			const float safeDt = (std::min)(dt, 0.10f);
			// Fast enough to remove jump-time bob, but smooth enough to avoid a visible pop.
			const float t = 1.0f - std::exp(-14.0f * safeDt);
			m_ambientVisualGroundBlend += (target - m_ambientVisualGroundBlend) * t;
			m_ambientVisualGroundBlend = std::clamp(m_ambientVisualGroundBlend, 0.0f, 1.0f);
		}

		// テクスチャ編集用状態
		int         m_editorTextureTargetPart = -1; // -1 = 全パーツ
		int         m_editorTextureRegionPreviewSlot = 0; // 0=Base, 1=Normal, 2=Height。保存しない。
		std::string m_editorLastTexturePath;        // 直前に選択したテクスチャパス
		std::vector<PartMaterialOverride> m_partOverrides;
		// Scene JSON Load中だけ保持。同じModel + Material overrideの完成済みModelDataを再利用する。
		std::string m_sceneLoadMaterialVariantSignature;

		// Inspector描画中だけ有効。複数選択されたcmp_ModelRendererへ
		// 共通POMを適用するため、現在のWorld/EntityをDraw callbackから渡す。
		World* m_editorWorld = nullptr;
		Entity m_editorEntity{};

		bool HasModel() const
		{
			return !std::holds_alternative<std::monostate>(model);
		}

		bool HasPhase(DrawPhase3D phase) const
		{
			return static_cast<std::uint32_t>(drawPhase & phase) != 0u;
		}

		void SetModel(const std::shared_ptr<ModelWork>& m)
		{
			model = m;
		}

		void SetModel(const std::shared_ptr<ModelData>& m)
		{
			model = m;
		}

		static std::string NormalizeSlashes(std::string s)
		{
			return StringUtil::NormalizeSlashesCopy(s);
		}

		static std::string GetLowerExtensionNoThrow(const std::string& p)
		{
			std::string normalized = NormalizeSlashes(p);
			const size_t slashPos = normalized.find_last_of('/');
			const size_t dotPos = normalized.find_last_of('.');
			if (dotPos == std::string::npos) return {};
			if (slashPos != std::string::npos && dotPos < slashPos) return {};
			return StringUtil::ToLowerAsciiCopy(normalized.substr(dotPos));
		}

		static bool IsSupportedModelPath(const std::string& p)
		{
			const auto ext = GetLowerExtensionNoThrow(p);
			return (ext == ".gltf" || ext == ".glb");
		}

		static bool IsSupportedTexturePath(const std::string& p)
		{
			const auto ext = GetLowerExtensionNoThrow(p);
			return (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
				ext == ".bmp" || ext == ".tga" || ext == ".dds" ||
				ext == ".tif" || ext == ".tiff");
		}

		static bool OpenModelFileDialog(std::string& filepath)
		{
			return Win32FileDialog::OpenModelFileDialog(nullptr, filepath);
		}

		static bool OpenTextureFileDialog(std::string& filepath)
		{
			return Win32FileDialog::OpenTextureFileDialog(nullptr, filepath);
		}

		static std::string EnsureDialogDirectoryPath(std::string dir)
		{
			dir = NormalizeSlashes(std::move(dir));
			if (!dir.empty() && dir.back() != '/')
			{
				dir.push_back('/');
			}
			return dir;
		}

		static std::string ParentDirectoryUtf8NoThrow(const std::string& filePath)
		{
			const std::string normalized = NormalizeSlashes(filePath);
			if (normalized.empty()) return {};

			try
			{
				const auto parent = Win32PathUtils::Utf8ToFsPath(normalized).parent_path();
				if (parent.empty()) return {};
				return EnsureDialogDirectoryPath(Win32PathUtils::FsPathToUtf8Generic(parent));
			}
			catch (...)
			{
				const size_t pos = normalized.find_last_of('/');
				if (pos == std::string::npos) return {};
				return EnsureDialogDirectoryPath(normalized.substr(0, pos));
			}
		}

		static bool ProjectDirectoryExistsUtf8NoThrow(const std::string& dirPath)
		{
			try
			{
				const std::string normalized = NormalizeSlashes(dirPath);
				if (normalized.empty()) return false;

				std::filesystem::path fsPath = Win32PathUtils::Utf8ToFsPath(normalized);
				if (fsPath.is_relative())
				{
					const std::filesystem::path projectRoot = Win32PathUtils::GetProjectRootPath();
					if (!projectRoot.empty())
					{
						fsPath = (projectRoot / fsPath).lexically_normal();
					}
				}

				return Win32PathUtils::DirectoryExistsWideNoThrow(fsPath.wstring());
			}
			catch (...)
			{
				return false;
			}
		}

		std::string BuildModelLocalTextureDialogStartPath(const std::string& currentSelectionPath) const
		{
			const std::string current = NormalizeSlashes(currentSelectionPath);
			if (!current.empty() && current != "(multiple values)" && IsSupportedTexturePath(current))
			{
				return current;
			}

			const std::string modelDir = ParentDirectoryUtf8NoThrow(path);
			if (!modelDir.empty())
			{
				const char* textureDirs[] = { "Texture", "Textures", "textures", "texture" };
				for (const char* textureDir : textureDirs)
				{
					std::string candidate = modelDir + textureDir;
					candidate = EnsureDialogDirectoryPath(candidate);
					if (ProjectDirectoryExistsUtf8NoThrow(candidate))
					{
						return candidate;
					}
				}

				return modelDir;
			}

			return EnsureDialogDirectoryPath("Asset/Model");
		}

		std::shared_ptr<ModelData> GetModelDataShared() const
		{
			if (auto pData = std::get_if<std::shared_ptr<ModelData>>(&model))
			{
				return *pData;
			}
			if (auto pWork = std::get_if<std::shared_ptr<ModelWork>>(&model))
			{
				if (*pWork) return (*pWork)->GetData();
			}
			return {};
		}

		// 有無を見るだけの判定用。shared_ptrをコピーしないのでatomicな参照カウント操作が入らない。
		// 描画パスごとに毎フレーム呼ばれる箇所で使う。所有権は取らないので戻り値を保持しないこと。
		ModelData* GetModelDataRaw() const
		{
			if (auto pData = std::get_if<std::shared_ptr<ModelData>>(&model))
			{
				return pData->get();
			}
			if (auto pWork = std::get_if<std::shared_ptr<ModelWork>>(&model))
			{
				// GetData()は参照を返すため、一時オブジェクトを指す危険はない。
				if (*pWork) return (*pWork)->GetData().get();
			}
			return nullptr;
		}

		std::shared_ptr<ModelWork> GetModelWorkShared() const
		{
			if (auto pWork = std::get_if<std::shared_ptr<ModelWork>>(&model))
			{
				return *pWork;
			}
			return {};
		}

		std::shared_ptr<ModelWork> EnsureModelWorkInstance()
		{
			if (auto wk = GetModelWorkShared()) return wk;

			auto data = GetModelDataShared();
			if (!data) return {};

			auto work = std::make_shared<ModelWork>(data);
			model = work;
			return work;
		}

		static std::string NormalizeMotionSearchKey(std::string value)
		{
			value = StringUtil::ToLowerAsciiCopy(std::move(value));
			std::string key;
			key.reserve(value.size());
			for (unsigned char c : value)
			{
				if (std::isalnum(c)) key.push_back(static_cast<char>(c));
			}
			return key;
		}

		static const char* AutoMotionStateLabel(AutoMotionState state)
		{
			switch (state)
			{
			case AutoMotionState::Idle: return "Idle";
			case AutoMotionState::Walk: return "Walk";
			case AutoMotionState::Run: return "Run";
			case AutoMotionState::Jump: return "Jump";
			case AutoMotionState::Fall: return "Fall";
			case AutoMotionState::Land: return "Land";
			default: return "None";
			}
		}

		AutoMotionSlot* GetAutoMotionSlot(AutoMotionState state)
		{
			switch (state)
			{
			case AutoMotionState::Idle: return &autoMotionIdle;
			case AutoMotionState::Walk: return &autoMotionWalk;
			case AutoMotionState::Run: return &autoMotionRun;
			case AutoMotionState::Jump: return &autoMotionJump;
			case AutoMotionState::Fall: return &autoMotionFall;
			case AutoMotionState::Land: return &autoMotionLand;
			default: return nullptr;
			}
		}

		const AutoMotionSlot* GetAutoMotionSlot(AutoMotionState state) const
		{
			return const_cast<cmp_ModelRenderer*>(this)->GetAutoMotionSlot(state);
		}

		int ResolveAutoMotionAnimationIndex(const AutoMotionSlot& slot) const
		{
			auto data = GetModelDataShared();
			if (!data) return -1;
			const auto& anims = data->GetAnimations();

			if (!slot.motionName.empty())
			{
				for (int i = 0; i < static_cast<int>(anims.size()); ++i)
				{
					if (anims[static_cast<size_t>(i)].name == slot.motionName) return i;
				}
			}
			if (slot.motionIndex >= 0 && slot.motionIndex < static_cast<int>(anims.size())) return slot.motionIndex;
			return -1;
		}

		void RefreshAnimationReferences()
		{
			auto data = GetModelDataShared();
			if (!data) return;
			const auto& anims = data->GetAnimations();

			auto resolveByName = [&](const std::string& name, int fallback) -> int
			{
				if (!name.empty())
				{
					for (int i = 0; i < static_cast<int>(anims.size()); ++i)
					{
						if (anims[static_cast<size_t>(i)].name == name) return i;
					}
				}
				return (fallback >= 0 && fallback < static_cast<int>(anims.size())) ? fallback : -1;
			};

			for (auto& cue : motionCues) cue.motionIndex = resolveByName(cue.motionName, cue.motionIndex);
			AutoMotionSlot* slots[] = { &autoMotionIdle, &autoMotionWalk, &autoMotionRun, &autoMotionJump, &autoMotionFall, &autoMotionLand };
			for (AutoMotionSlot* slot : slots) slot->motionIndex = resolveByName(slot->motionName, slot->motionIndex);

			if (m_editorSelectedAnimationIndex < 0 || m_editorSelectedAnimationIndex >= static_cast<int>(anims.size()))
			{
				m_editorSelectedAnimationIndex = anims.empty() ? -1 : 0;
			}
		}

		void ResetAutoMotionRuntime()
		{
			m_autoMotionHasPreviousPosition = false;
			m_autoMotionHorizontalSpeed = 0.0f;
			m_autoMotionVerticalSpeed = 0.0f;
			m_autoMotionAirPhase = 0;
			m_autoMotionCurrentState = AutoMotionState::None;
			m_autoMotionOverrideActive = false;
			m_autoMotionOverrideLoop = false;
			m_autoMotionOverrideReturn = true;
			m_autoMotionOverrideAnimationIndex = -1;
		}

		void BeginAutoMotionOverride(int animationIndex, bool loop, bool returnToAuto)
		{
			m_autoMotionOverrideActive = true;
			m_autoMotionOverrideAnimationIndex = animationIndex;
			m_autoMotionOverrideLoop = loop;
			m_autoMotionOverrideReturn = returnToAuto;
		}

		void ClearAutoMotionOverride()
		{
			m_autoMotionOverrideActive = false;
			m_autoMotionOverrideAnimationIndex = -1;
			m_autoMotionOverrideLoop = false;
			m_autoMotionOverrideReturn = true;
			m_autoMotionCurrentState = AutoMotionState::None;
		}

		bool ApplyAnimationSourceFromPath(const std::string& inPath, bool updateStoredPath = true)
		{
			m_animationImportReport = {};
			try
			{
				const std::string normalized = MakePortableAssetPathForStore(inPath);
				if (!IsSupportedModelPath(normalized))
				{
					m_animationImportReport.error = "Animation source must be .gltf or .glb.";
					m_animationSourceLoaded = false;
					return false;
				}

				auto editable = EnsureEditableModelData();
				if (!editable)
				{
					m_animationImportReport.error = "Load the target model before importing animations.";
					m_animationSourceLoaded = false;
					return false;
				}

				const std::string resolved = ResolveAssetPathForLoad(normalized);
				ModelData::AnimationImportOptions options;
				options.replaceExisting = animationSourceReplaceExisting;
				options.includeTranslation = animationSourceIncludeTranslation;
				options.includeRotation = true;
				options.includeScale = animationSourceIncludeScale;
				options.keepRootMotion = animationSourceKeepRootMotion;
				options.simplifyClipNames = animationSourceSimplifyNames;
				options.overwriteDuplicateNames = true;
				options.autoTranslationScale = animationSourceAutoTranslationScale;
				options.translationScale = std::clamp(animationSourceTranslationScale, 0.0001f, 10000.0f);

				if (!editable->ImportAnimationsFromGltf(resolved.empty() ? normalized : resolved, options, &m_animationImportReport))
				{
					m_animationSourceLoaded = false;
					return false;
				}

				if (updateStoredPath) animationSourcePath = normalized;
				m_animationSourceLoaded = true;
				if (auto work = GetModelWorkShared()) work->StopAnimation();
				RefreshAnimationReferences();

				const bool hasConfiguredAutoMotion =
					!autoMotionIdle.motionName.empty() || autoMotionIdle.motionIndex >= 0 ||
					!autoMotionWalk.motionName.empty() || autoMotionWalk.motionIndex >= 0 ||
					!autoMotionRun.motionName.empty() || autoMotionRun.motionIndex >= 0 ||
					!autoMotionJump.motionName.empty() || autoMotionJump.motionIndex >= 0 ||
					!autoMotionFall.motionName.empty() || autoMotionFall.motionIndex >= 0 ||
					!autoMotionLand.motionName.empty() || autoMotionLand.motionIndex >= 0;
				if (!hasConfiguredAutoMotion) AutoAssignHumanoidMotions();

				ResetAutoMotionRuntime();
				return true;
			}
			catch (...)
			{
				m_animationImportReport.error = "Unexpected error while importing animation source.";
				m_animationSourceLoaded = false;
				return false;
			}
		}

		bool ReloadAnimationSource()
		{
			if (animationSourcePath.empty()) return false;
			return ApplyAnimationSourceFromPath(animationSourcePath, false);
		}

		void ClearAnimationSourceAndReloadModel()
		{
			animationSourcePath.clear();
			m_animationSourceLoaded = false;
			m_animationImportReport = {};
			if (!path.empty()) ReloadModelFromCurrentPath();
			ResetAutoMotionRuntime();
		}

		int AutoAssignHumanoidMotions()
		{
			auto data = GetModelDataShared();
			if (!data) return 0;
			const auto& anims = data->GetAnimations();

			auto findPreferred = [&](std::initializer_list<const char*> preferred,
				std::initializer_list<const char*> excluded) -> int
			{
				for (const char* preferredText : preferred)
				{
					const std::string preferredKey = NormalizeMotionSearchKey(preferredText ? preferredText : "");
					for (int i = 0; i < static_cast<int>(anims.size()); ++i)
					{
						const std::string key = NormalizeMotionSearchKey(anims[static_cast<size_t>(i)].name);
						bool rejected = false;
						for (const char* excludedText : excluded)
						{
							const std::string excludedKey = NormalizeMotionSearchKey(excludedText ? excludedText : "");
							if (!excludedKey.empty() && key.find(excludedKey) != std::string::npos) { rejected = true; break; }
						}
						if (!rejected && !preferredKey.empty() && key.find(preferredKey) != std::string::npos) return i;
					}
				}
				return -1;
			};

			auto assign = [&](AutoMotionSlot& slot, int index, bool loop)
			{
				if (index < 0 || index >= static_cast<int>(anims.size())) return false;
				slot.motionIndex = index;
				slot.motionName = anims[static_cast<size_t>(index)].name;
				slot.loop = loop;
				return true;
			};

			int assigned = 0;
			assigned += assign(autoMotionIdle,
				findPreferred({ "Idle_A", "Idle_B", "Idle" }, { "Fishing", "Sit", "Lie", "Ranged", "Melee", "Skeleton", "Jump" }), true) ? 1 : 0;
			assigned += assign(autoMotionWalk,
				findPreferred({ "Walking_A", "Walking_B", "Walking", "Walk" }, { "Backward", "Strafe", "Skeleton" }), true) ? 1 : 0;
			assigned += assign(autoMotionRun,
				findPreferred({ "Running_A", "Running_B", "Running", "Run" }, { "Strafe", "Bow", "Rifle" }), true) ? 1 : 0;
			assigned += assign(autoMotionJump,
				findPreferred({ "Jump_Start", "Jump_Full_Short", "Jump_Full", "Jump" }, { "Land", "Idle", "Attack" }), false) ? 1 : 0;
			assigned += assign(autoMotionFall,
				findPreferred({ "Jump_Idle", "Falling", "Fall" }, { "Land" }), true) ? 1 : 0;
			assigned += assign(autoMotionLand,
				findPreferred({ "Jump_Land", "Landing", "Land" }, {}), false) ? 1 : 0;
			return assigned;
		}

		bool PlayAutoMotionState(AutoMotionState state, bool forceRestart = false)
		{
			AutoMotionSlot* slot = GetAutoMotionSlot(state);
			if (!slot) return false;
			const int animationIndex = ResolveAutoMotionAnimationIndex(*slot);
			if (animationIndex < 0) return false;

			auto work = EnsureModelWorkInstance();
			if (!work) return false;
			const float speed = std::clamp(slot->speed, 0.0f, 8.0f);
			const float blend = std::clamp(slot->blendSeconds, 0.0f, 2.0f);
			const bool changed = m_autoMotionCurrentState != state || work->GetCurrentAnimationIndex() != animationIndex;

			if (changed || forceRestart)
			{
				work->PlayAnimationCrossFade(animationIndex, slot->loop, 0.0f, blend);
			}
			else
			{
				work->SetAnimationLoop(slot->loop);
			}
			work->SetAnimationSpeed(speed);
			m_autoMotionCurrentState = state;
			m_editorSelectedAnimationIndex = animationIndex;
			return true;
		}

		void UpdateAutoMotionFromWorldPosition(const DirectX::XMFLOAT3& worldPosition, float dt)
		{
			if (!autoMotionEnabled)
			{
				m_autoMotionHasPreviousPosition = false;
				return;
			}

			if (auto work = GetModelWorkShared(); m_autoMotionOverrideActive)
			{
				if (!work || work->GetCurrentAnimationIndex() != m_autoMotionOverrideAnimationIndex)
				{
					ClearAutoMotionOverride();
				}
				else if (!m_autoMotionOverrideLoop && work->IsCurrentAnimationFinished())
				{
					if (m_autoMotionOverrideReturn) ClearAutoMotionOverride();
					else return;
				}
				else
				{
					return;
				}
			}

			const float safeDt = std::clamp(dt, 0.0f, 0.1f);
			if (!m_autoMotionHasPreviousPosition)
			{
				m_autoMotionPreviousPosition = worldPosition;
				m_autoMotionHasPreviousPosition = true;
				PlayAutoMotionState(AutoMotionState::Idle);
				return;
			}

			float rawHorizontal = 0.0f;
			float rawVertical = 0.0f;
			if (safeDt > 0.000001f)
			{
				const float dx = worldPosition.x - m_autoMotionPreviousPosition.x;
				const float dy = worldPosition.y - m_autoMotionPreviousPosition.y;
				const float dz = worldPosition.z - m_autoMotionPreviousPosition.z;
				rawHorizontal = std::sqrt(dx * dx + dz * dz) / safeDt;
				rawVertical = dy / safeDt;
			}
			m_autoMotionPreviousPosition = worldPosition;

			const float smoothing = std::clamp(autoMotionVelocitySmoothing, 0.0f, 60.0f);
			const float alpha = smoothing <= 0.0f ? 1.0f : (1.0f - std::exp(-smoothing * safeDt));
			m_autoMotionHorizontalSpeed += (rawHorizontal - m_autoMotionHorizontalSpeed) * alpha;
			m_autoMotionVerticalSpeed += (rawVertical - m_autoMotionVerticalSpeed) * alpha;

			auto locomotionState = [&]()
			{
				const float walk = std::max(0.0f, autoMotionWalkThreshold);
				const float run = std::max(walk, autoMotionRunThreshold);
				if (m_autoMotionHorizontalSpeed >= run) return AutoMotionState::Run;
				if (m_autoMotionHorizontalSpeed >= walk) return AutoMotionState::Walk;
				return AutoMotionState::Idle;
			};

			AutoMotionState desired = locomotionState();
			const float jumpThreshold = std::max(0.0f, autoMotionJumpThreshold);
			const float fallThreshold = std::max(0.0f, autoMotionFallThreshold);
			const float landThreshold = std::max(0.0f, autoMotionLandThreshold);

			if (m_autoMotionAirPhase == 0)
			{
				if (rawVertical > jumpThreshold)
				{
					m_autoMotionAirPhase = 1;
					desired = AutoMotionState::Jump;
				}
				else if (rawVertical < -fallThreshold)
				{
					m_autoMotionAirPhase = 2;
					desired = AutoMotionState::Fall;
				}
			}
			else if (m_autoMotionAirPhase == 1)
			{
				if (rawVertical < -fallThreshold)
				{
					m_autoMotionAirPhase = 2;
					desired = AutoMotionState::Fall;
				}
				else desired = AutoMotionState::Jump;
			}
			else
			{
				if (std::fabs(rawVertical) <= landThreshold)
				{
					m_autoMotionAirPhase = 0;
					desired = ResolveAutoMotionAnimationIndex(autoMotionLand) >= 0 ? AutoMotionState::Land : locomotionState();
				}
				else desired = AutoMotionState::Fall;
			}

			if (m_autoMotionCurrentState == AutoMotionState::Land)
			{
				if (auto work = GetModelWorkShared(); work && !work->IsCurrentAnimationFinished()) return;
				desired = locomotionState();
			}

			if (!PlayAutoMotionState(desired) && desired != AutoMotionState::Idle)
			{
				PlayAutoMotionState(locomotionState());
			}
		}

		bool PlaySelectedAnimation(bool restart = true)
		{
			auto data = GetModelDataShared();
			if (!data) return false;

			const auto& anims = data->GetAnimations();
			if (anims.empty()) return false;

			if (m_editorSelectedAnimationIndex < 0 || m_editorSelectedAnimationIndex >= (int)anims.size())
				m_editorSelectedAnimationIndex = 0;

			auto work = EnsureModelWorkInstance();
			if (!work) return false;

			const float blend = (std::clamp)(m_editorMotionBlendSeconds, 0.0f, 2.0f);
			if (restart)
			{
				work->PlayAnimationCrossFade(m_editorSelectedAnimationIndex, m_editorAnimationLoop, 0.0f, blend);
			}
			else if (work->GetCurrentAnimationIndex() != m_editorSelectedAnimationIndex)
			{
				work->PlayAnimationCrossFade(m_editorSelectedAnimationIndex, m_editorAnimationLoop, 0.0f, blend);
			}
			else
			{
				work->SetAnimationLoop(m_editorAnimationLoop);
			}
			return true;
		}

		void StopSelectedAnimation()
		{
			if (auto work = GetModelWorkShared())
			{
				work->StopAnimation();
			}
			ClearAutoMotionOverride();
		}

		MotionCue* FindMotionCue(std::string_view name)
		{
			for (auto& cue : motionCues)
			{
				if (cue.name == name) return &cue;
			}
			return nullptr;
		}

		const MotionCue* FindMotionCue(std::string_view name) const
		{
			for (const auto& cue : motionCues)
			{
				if (cue.name == name) return &cue;
			}
			return nullptr;
		}

		std::string MakeUniqueMotionCueName(std::string_view baseName = "NewMotionCue") const
		{
			const std::string base = baseName.empty() ? std::string("NewMotionCue") : std::string(baseName);
			if (!FindMotionCue(base)) return base;

			for (int i = 2; i < 1000; ++i)
			{
				char buffer[96]{};
				std::snprintf(buffer, sizeof(buffer), "%s_%d", base.c_str(), i);
				if (!FindMotionCue(buffer)) return buffer;
			}
			return base + "_Copy";
		}

		std::string MakeMotionCueNameFromAnimation(int index) const
		{
			auto data = GetModelDataShared();
			if (!data) return "NewMotionCue";

			const auto& anims = data->GetAnimations();
			if (index < 0 || index >= static_cast<int>(anims.size())) return "NewMotionCue";

			const auto& clip = anims[static_cast<size_t>(index)];
			return clip.name.empty() ? ("Animation_" + std::to_string(index)) : clip.name;
		}

		MotionCue& AddMotionCue(std::string_view baseName = "NewMotionCue")
		{
			MotionCue cue;
			cue.name = MakeUniqueMotionCueName(baseName);
			motionCues.push_back(std::move(cue));
			return motionCues.back();
		}

		MotionCue& AddMotionCueFromAnimation(int animationIndex)
		{
			MotionCue& cue = AddMotionCue(MakeMotionCueNameFromAnimation(animationIndex));
			ApplyAnimationToMotionCue(cue, animationIndex);
			return cue;
		}

		MotionCue& EnsureMotionCue(std::string_view name)
		{
			const std::string resolvedName = name.empty() ? MakeUniqueMotionCueName("NewMotionCue") : std::string(name);
			if (MotionCue* cue = FindMotionCue(resolvedName)) return *cue;

			MotionCue cue;
			cue.name = resolvedName;
			motionCues.push_back(std::move(cue));
			return motionCues.back();
		}

		void ApplyAnimationToMotionCue(MotionCue& cue, int animationIndex)
		{
			auto data = GetModelDataShared();
			if (!data)
			{
				cue.motionIndex = -1;
				cue.motionName.clear();
				return;
			}

			const auto& anims = data->GetAnimations();
			if (animationIndex < 0 || animationIndex >= static_cast<int>(anims.size()))
			{
				cue.motionIndex = -1;
				cue.motionName.clear();
				return;
			}

			cue.motionIndex = animationIndex;
			cue.motionName = anims[static_cast<size_t>(animationIndex)].name;
		}

		int ResolveMotionCueAnimationIndex(const MotionCue& cue) const
		{
			auto data = GetModelDataShared();
			if (!data) return -1;

			const auto& anims = data->GetAnimations();
			// Animation Set再読込でindex順が変わっても、保存済み名前を優先して正しいMotionへ戻す。
			if (!cue.motionName.empty())
			{
				for (int i = 0; i < static_cast<int>(anims.size()); ++i)
				{
					if (anims[static_cast<size_t>(i)].name == cue.motionName) return i;
				}
			}

			if (cue.motionIndex >= 0 && cue.motionIndex < static_cast<int>(anims.size())) return cue.motionIndex;
			return -1;
		}

		bool PlayMotionCue(MotionCue& cue)
		{
			if (!enabled || !cue.enabled) return false;
			if (cue.runtimeCooldown > 0.0f) return false;

			const int animationIndex = ResolveMotionCueAnimationIndex(cue);
			if (animationIndex < 0) return false;

			auto work = EnsureModelWorkInstance();
			if (!work) return false;

			const float speed = (std::clamp)(cue.speed, 0.0f, 8.0f);
			const float blend = (std::clamp)(cue.blendSeconds, 0.0f, 2.0f);

			if (cue.restart || work->GetCurrentAnimationIndex() != animationIndex)
			{
				work->PlayAnimationCrossFade(animationIndex, cue.loop, cue.startTime, blend);
				work->SetAnimationSpeed(speed);
			}
			else
			{
				work->SetAnimationSpeed(speed);
				work->SetAnimationLoop(cue.loop);
			}

			m_editorSelectedAnimationIndex = animationIndex;
			m_editorAnimationLoop = cue.loop;
			if (cue.blockAutoMotion) BeginAutoMotionOverride(animationIndex, cue.loop, cue.returnToAutoMotion);
			cue.runtimeCooldown = (std::max)(0.0f, cue.cooldownSeconds);
			return true;
		}

		void StopMotionCue(MotionCue& cue)
		{
			const int animationIndex = ResolveMotionCueAnimationIndex(cue);
			if (auto work = GetModelWorkShared())
			{
				work->StopAnimation();
			}
			if (m_autoMotionOverrideAnimationIndex == animationIndex) ClearAutoMotionOverride();
			cue.requestStop = false;
		}

		void RequestPlayMotionCue(std::string_view name)
		{
			if (MotionCue* cue = FindMotionCue(name)) cue->requestPlay = true;
		}

		void RequestStopMotionCue(std::string_view name)
		{
			if (MotionCue* cue = FindMotionCue(name)) cue->requestStop = true;
		}

		void RequestStopAllMotions()
		{
			requestStopAllMotions = true;
		}

		void ClearMotionRuntime()
		{
			requestStopAllMotions = false;
			for (auto& cue : motionCues)
			{
				cue.requestPlay = false;
				cue.requestStop = false;
				cue.runtimeCooldown = 0.0f;
			}
			ResetAutoMotionRuntime();
		}

		void UpdateMotionCues(float dt)
		{
			if (dt < 0.0f) dt = 0.0f;

			if (requestStopAllMotions)
			{
				StopSelectedAnimation();
				for (auto& cue : motionCues)
				{
					cue.requestPlay = false;
					cue.requestStop = false;
				}
				requestStopAllMotions = false;
			}

			for (auto& cue : motionCues)
			{
				if (cue.runtimeCooldown > 0.0f)
				{
					cue.runtimeCooldown -= dt;
					if (cue.runtimeCooldown < 0.0f) cue.runtimeCooldown = 0.0f;
				}

				if (cue.requestStop)
				{
					StopMotionCue(cue);
				}

				if (cue.requestPlay)
				{
					const bool played = PlayMotionCue(cue);
					if (played)
					{
						cue.requestPlay = false;
					}
					else
					{
						// Scene/asset loading can deliver the NodeGraph request one frame before
						// ModelData is attached. Do not consume that request just because the
						// asynchronous model is not ready yet. Once model data exists, an invalid
						// cue is considered a real configuration error and the request is cleared
						// instead of retrying forever every frame.
						auto data = GetModelDataShared();
						if (data) cue.requestPlay = false;
					}
				}
			}
		}


		std::shared_ptr<ModelData> EnsureEditableModelData()
		{
			if (auto work = GetModelWorkShared())
			{
				auto data = work->GetData();
				if (!data) return {};

				// GetData() はローカル shared_ptr へコピーされるため、ModelWorkが所有する単独データでも参照数は2になる。
				// ImGui の DragFloat 毎フレームでクローンしないようにする。
				if (data.use_count() <= 2)
				{
					return data;
				}

				auto cloned = std::make_shared<ModelData>(*data);
				work->SetModelData(cloned);
				return cloned;
			}

			auto data = GetModelDataShared();
			if (!data) return {};

			auto cloned = std::make_shared<ModelData>(*data);
			auto work = std::make_shared<ModelWork>(cloned);
			model = work;
			return cloned;
		}

		void EnsurePartOverrideSize(size_t count)
		{
			m_partOverrides.resize(count);
			if (m_editorTextureTargetPart >= static_cast<int>(count))
			{
				m_editorTextureTargetPart = -1;
			}
		}

		static std::string GetMeshPartDisplayName(const ModelData& data, size_t index)
		{
			std::string label = "Part " + std::to_string(index);
			const auto& parts = data.GetMeshParts();
			if (index < parts.size())
			{
				const int nodeIndex = parts[index].nodeIndex;
				const auto& nodes = data.GetNodes();
				if (nodeIndex >= 0 && nodeIndex < static_cast<int>(nodes.size()) &&
					!nodes[(size_t)nodeIndex].name.empty())
				{
					label += " [" + nodes[(size_t)nodeIndex].name + "]";
				}
			}
			return label;
		}

		static bool HasAnyTextureOverride(const PartMaterialOverride& ov)
		{
			return !ov.baseColorTexturePath.empty() ||
				   !ov.normalTexturePath.empty() ||
				   !ov.heightTexturePath.empty();
		}

		static bool HasAnyMaterialSettingOverride(const PartMaterialOverride& ov)
		{
			return ov.overrideSurfaceSettings ||
				   ov.overridePomSettings ||
				   ov.overrideDetailUvSettings ||
				   ov.overrideTextureRegionSettings ||
				   ov.forceWhiteBaseColor ||
				   ov.overrideMaterialSettings; // 古い保存シーンとの互換用。
		}

		static bool NeedsOverrideApplication(const PartMaterialOverride& ov)
		{
			return HasAnyTextureOverride(ov) || HasAnyMaterialSettingOverride(ov);
		}

		void SyncPartOverridesFromLoadedModel()
		{
			auto data = GetModelDataShared();
			if (!data) return;

			const auto& parts = data->GetMeshParts();
			EnsurePartOverrideSize(parts.size());

			for (size_t i = 0; i < parts.size(); ++i)
			{
				auto& ov = m_partOverrides[i];
				const auto& mat = parts[i].material;

				if (!ov.overrideSurfaceSettings && !ov.overrideMaterialSettings)
				{
					ov.baseColorFactor = mat.GetBaseColorFactor();
					ov.metallic = mat.GetMetallic();
					ov.roughness = mat.GetRoughness();
					ov.ior = mat.GetIOR();
					ov.specularStrength = mat.GetSpecularStrength();
					ov.aoStrength = mat.GetAOStrength();
					ov.clearcoat = mat.GetClearcoat();
					ov.transmission = mat.GetTransmission();
					ov.emissiveColor = mat.GetEmissive();
					ov.emissiveIntensity = 1.0f;
					ov.shadingModel = static_cast<int>(mat.GetShadingModel());
				}

				if (!ov.overridePomSettings && !ov.overrideMaterialSettings)
				{
					ov.enablePOM = mat.IsParallaxOcclusionEnabled();
					ov.pomHeightScale = mat.GetParallaxHeightScale();
					ov.pomMinLayers = mat.GetParallaxMinLayers();
					ov.pomMaxLayers = mat.GetParallaxMaxLayers();
					ov.pomMaxTexCoordOffset = mat.GetParallaxMaxTexCoordOffset();
				}

				if (!ov.overrideDetailUvSettings && !ov.overrideMaterialSettings)
				{
					ov.normalStrength = mat.GetNormalMapStrength();
					ov.detailUvMapMode = static_cast<int>(mat.GetDetailUvMapMode());
					ov.detailUvClampToEdge = mat.GetDetailUvClampToEdge();
					ov.detailUvScale = mat.GetDetailUvScale();
					ov.detailUvOffset = mat.GetDetailUvOffset();
					ov.detailUvScrollSpeed = mat.GetDetailUvScrollSpeed();
				}

				if (!ov.overrideTextureRegionSettings && !ov.overrideMaterialSettings)
				{
					ov.textureUvMin = mat.GetTextureUvRegionMin();
					ov.textureUvMax = mat.GetTextureUvRegionMax();
					ov.textureUvRotationDegrees = DirectX::XMConvertToDegrees(mat.GetTextureUvRotationRadians());
					ov.textureFlipX = mat.GetTextureUvFlipX();
					ov.textureFlipY = mat.GetTextureUvFlipY();
					ov.textureRepeatEnabled = mat.GetTextureUvRepeatEnabled();
					ov.textureRepeatX = static_cast<int>(mat.GetTextureUvRepeatX());
					ov.textureRepeatY = static_cast<int>(mat.GetTextureUvRepeatY());
					ov.baseTextureBrightness = mat.GetBaseTextureBrightness();
				}
			}
		}

		static void InvalidateMaterialDescriptorTables()
		{
			// テクスチャ選択 / クリアで Material のテクスチャポインタと SRV リビジョンが変わる。
			// コピー済みディスクリプタテーブルキャッシュを巻き戻し、古い組み合わせの蓄積を防ぐ。
			ShaderManager::Instance().Standard().ResetMaterialTables();
		}

		static void BindTextureToMaterialSlot(Texture& texture, Material& material, int slot)
		{
			switch (slot)
			{
			case 0:
				material.SetBaseColorTexture(&texture);
				break;
			case 1:
				material.SetNormalTexture(&texture);
				break;
			case 2:
				material.SetHeightTexture(&texture);
				break;
			default:
				break;
			}
		}

		bool ApplySingleTextureOverride(Texture& texture, Material& material, const Texture& loadedTexture, int slot)
		{
			if (loadedTexture.GetSrvGpuHandle().ptr == 0) return false;

			// すでに読み込んだGPUリソース / ディスクリプタをコピーし、
			// メッシュパーツごとに同じ画像を再デコード・再アップロードしない。
			// All Parts モードで POM テクスチャ適用時にFPSが落ちる問題の主な対策。
			texture = loadedTexture;
			BindTextureToMaterialSlot(texture, material, slot);
			return true;
		}

		static std::string MakePortableAssetPathForStore(const std::string& inPath)
		{
			const std::string normalized = NormalizeSlashes(inPath);
			if (normalized.empty()) return {};

			const std::string portable = Win32PathUtils::MakePortableProjectPathUtf8NoThrow(normalized.c_str());
			return portable.empty() ? normalized : NormalizeSlashes(portable);
		}

		static std::string ResolveAssetPathForLoad(const std::string& inPath)
		{
			const std::string stored = MakePortableAssetPathForStore(inPath);
			if (stored.empty()) return {};

			const std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(stored.c_str());
			return resolved.empty() ? stored : NormalizeSlashes(resolved);
		}

		static std::string MakePortableTexturePathForStore(const std::string& inTexPath)
		{
			// ダイアログは絶対パスを返すことがある。保存値はできるだけ
			// Asset/... のプロジェクト相対パスへ寄せて、別PC/別フォルダでも壊れにくくする。
			return MakePortableAssetPathForStore(inTexPath);
		}

		static std::string ResolveTexturePathForLoad(const std::string& inTexPath)
		{
			// 実ロード時は現在ディレクトリ基準ではなく、ProjectRoot/Asset も含めて解決する。
			// これをしないと Project1.exe の作業ディレクトリ次第で、選択済みテクスチャを見失う。
			return ResolveAssetPathForLoad(inTexPath);
		}

		static std::string FindTextureByFileNameFallback(const std::string& storedPath, const std::string& resolvedPath)
		{
			// Material画像のフォルダ構成がAsset整理で変わっても、同じファイル名なら復旧する。
			// 通常経路で読めた場合は走らないため、通常のSceneロード速度には影響しない。
			static std::mutex s_fallbackMutex;
			static std::unordered_map<std::string, std::string> s_fallbackCache;
			const std::string cacheKey = StringUtil::ToLowerAsciiCopy(NormalizeSlashes(storedPath));
			std::lock_guard<std::mutex> lock(s_fallbackMutex);
			if (auto it = s_fallbackCache.find(cacheKey); it != s_fallbackCache.end()) return it->second;

			const std::filesystem::path requested = Win32PathUtils::Utf8ToFsPath(
				resolvedPath.empty() ? storedPath : resolvedPath);
			const std::string wantedName = StringUtil::ToLowerAsciiCopy(Win32PathUtils::FsPathToUtf8Generic(requested.filename()));
			const std::string wantedStem = StringUtil::ToLowerAsciiCopy(Win32PathUtils::FsPathToUtf8Generic(requested.stem()));
			if (wantedName.empty())
			{
				s_fallbackCache.emplace(cacheKey, std::string{});
				return {};
			}

			std::vector<std::filesystem::path> roots;
			const std::string normalizedStored = NormalizeSlashes(storedPath);
			const std::string lowerStored = StringUtil::ToLowerAsciiCopy(normalizedStored);
			const std::string villageToken = "/village/";
			if (const size_t pos = lowerStored.find(villageToken); pos != std::string::npos)
			{
				const std::string logicalPackRoot = normalizedStored.substr(0, pos + villageToken.size() - 1u);
				const std::string resolvedPackRoot = ResolveAssetPathForLoad(logicalPackRoot);
				if (!resolvedPackRoot.empty()) roots.push_back(Win32PathUtils::Utf8ToFsPath(resolvedPackRoot));
			}
			for (const char* logicalRoot : { "Asset/Texture", "Asset/Model/MyGame" })
			{
				const std::string resolvedRoot = ResolveAssetPathForLoad(logicalRoot);
				if (!resolvedRoot.empty()) roots.push_back(Win32PathUtils::Utf8ToFsPath(resolvedRoot));
			}

			std::string stemFallback;
			std::error_code ec;
			for (const auto& root : roots)
			{
				ec.clear();
				if (root.empty() || !std::filesystem::exists(root, ec) || ec) continue;
				std::size_t visited = 0;
				std::filesystem::recursive_directory_iterator it(
					root, std::filesystem::directory_options::skip_permission_denied, ec), end;
				for (; !ec && it != end && visited < 50000u; it.increment(ec), ++visited)
				{
					if (!it->is_regular_file(ec) || ec) { ec.clear(); continue; }
					const std::string candidateName = StringUtil::ToLowerAsciiCopy(Win32PathUtils::FsPathToUtf8Generic(it->path().filename()));
					if (candidateName == wantedName)
					{
						const std::string found = NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(it->path()));
						s_fallbackCache.emplace(cacheKey, found);
						return found;
					}
					if (stemFallback.empty())
					{
						const std::string candidateStem = StringUtil::ToLowerAsciiCopy(Win32PathUtils::FsPathToUtf8Generic(it->path().stem()));
						const std::string candidateUtf8 = NormalizeSlashes(Win32PathUtils::FsPathToUtf8Generic(it->path()));
						if (candidateStem == wantedStem && IsSupportedTexturePath(candidateUtf8)) stemFallback = candidateUtf8;
					}
				}
			}

			s_fallbackCache.emplace(cacheKey, stemFallback);
			return stemFallback;
		}

		static std::shared_ptr<Texture> LoadTextureFromAssetsCache(const std::string& inTexPath)
		{
			const std::string storedPath = MakePortableTexturePathForStore(inTexPath);
			if (storedPath.empty() || !IsSupportedTexturePath(storedPath)) return {};

			const std::string loadPath = ResolveTexturePathForLoad(storedPath);
			if (!loadPath.empty())
			{
				if (auto loaded = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(loadPath))) return loaded;
			}

			// 旧DataやAsset整理後のSceneで画像パスだけ古い場合も、白Materialへ落とさない。
			const std::string fallbackPath = FindTextureByFileNameFallback(storedPath, loadPath);
			if (fallbackPath.empty()) return {};
			return AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(fallbackPath));
		}

		bool ApplySingleTextureOverride(Texture& texture, Material& material, const std::string& texPath, int slot)
		{
			if (texPath.empty()) return true;
			auto loadedTexture = LoadTextureFromAssetsCache(texPath);
			if (!loadedTexture) return false;
			return ApplySingleTextureOverride(texture, material, *loadedTexture, slot);
		}

		static void NormalizeTextureUvRegion(DirectX::XMFLOAT2& minUv, DirectX::XMFLOAT2& maxUv)
		{
			minUv.x = std::clamp(minUv.x, 0.0f, 1.0f);
			minUv.y = std::clamp(minUv.y, 0.0f, 1.0f);
			maxUv.x = std::clamp(maxUv.x, 0.0f, 1.0f);
			maxUv.y = std::clamp(maxUv.y, 0.0f, 1.0f);

			if (maxUv.x < minUv.x) std::swap(maxUv.x, minUv.x);
			if (maxUv.y < minUv.y) std::swap(maxUv.y, minUv.y);

			if (maxUv.x - minUv.x < 0.001f)
			{
				if (minUv.x <= 0.999f) maxUv.x = minUv.x + 0.001f;
				else minUv.x = std::max(0.0f, maxUv.x - 0.001f);
			}
			if (maxUv.y - minUv.y < 0.001f)
			{
				if (minUv.y <= 0.999f) maxUv.y = minUv.y + 0.001f;
				else minUv.y = std::max(0.0f, maxUv.y - 0.001f);
			}
		}

		static Texture* GetPreviewTextureForSlot(const ModelData::MeshPart& part, int slot)
		{
			switch (slot)
			{
			case 1: return part.material.GetNormalTexture();
			case 2: return part.material.GetHeightTexture();
			default: return part.material.GetBaseColorTexture();
			}
		}

		static bool TextureIsPreviewable(const Texture* texture)
		{
			return texture && texture->GetResource() && texture->GetSrvGpuHandle().ptr != 0;
		}

		// 範囲選択でドラッグしている部分。
		enum class RegionDragMode : int { None = 0, LeftTop, RightTop, LeftBottom, RightBottom, Move, NewRect };

		// 選択範囲の外を暗くし、枠と四隅の取っ手を描く。corners は 左上・右上・左下・右下。
		static void DrawRegionPickerOverlay(ImDrawList* drawList, const ImVec2& imageMin, const ImVec2& imageMax,
			const ImVec2& rectMin, const ImVec2& rectMax, const ImVec2 (&corners)[4])
		{
			const ImU32 shadeColor = IM_COL32(0, 0, 0, 115);
			drawList->AddRectFilled(imageMin, ImVec2(imageMax.x, rectMin.y), shadeColor);
			drawList->AddRectFilled(ImVec2(imageMin.x, rectMax.y), imageMax, shadeColor);
			drawList->AddRectFilled(ImVec2(imageMin.x, rectMin.y), ImVec2(rectMin.x, rectMax.y), shadeColor);
			drawList->AddRectFilled(ImVec2(rectMax.x, rectMin.y), ImVec2(imageMax.x, rectMax.y), shadeColor);
			drawList->AddRect(rectMin, rectMax, IM_COL32(255, 230, 80, 255), 0.0f, 0, 2.0f);
			for (const ImVec2& corner : corners)
			{
				drawList->AddRectFilled(ImVec2(corner.x - 4.0f, corner.y - 4.0f), ImVec2(corner.x + 4.0f, corner.y + 4.0f), IM_COL32(255, 230, 80, 255));
				drawList->AddRect(ImVec2(corner.x - 4.0f, corner.y - 4.0f), ImVec2(corner.x + 4.0f, corner.y + 4.0f), IM_COL32(20, 20, 20, 255));
			}
		}

		// 押した位置から、角のリサイズ・内側の移動・新しい範囲の作成のどれかを決める。
		static RegionDragMode PickRegionDragMode(const ImVec2& mouse, const ImVec2 (&corners)[4], const ImVec2& rectMin, const ImVec2& rectMax)
		{
			constexpr float hit = 10.0f;
			for (int i = 0; i < 4; ++i)
			{
				if (std::fabs(mouse.x - corners[i].x) <= hit && std::fabs(mouse.y - corners[i].y) <= hit)
					return static_cast<RegionDragMode>(static_cast<int>(RegionDragMode::LeftTop) + i);
			}
			if (mouse.x >= rectMin.x && mouse.x <= rectMax.x && mouse.y >= rectMin.y && mouse.y <= rectMax.y) return RegionDragMode::Move;
			return RegionDragMode::NewRect;
		}

		// ドラッグ中のマウス UV から新しい範囲を作る。Move は範囲の大きさを保ったまま画像内に収める。
		static void ApplyRegionDrag(RegionDragMode mode, const DirectX::XMFLOAT2& mouseUv, const DirectX::XMFLOAT2& startMouseUv,
			const DirectX::XMFLOAT2& startMin, const DirectX::XMFLOAT2& startMax, DirectX::XMFLOAT2& newMin, DirectX::XMFLOAT2& newMax)
		{
			switch (mode)
			{
			case RegionDragMode::LeftTop: newMin = mouseUv; break;
			case RegionDragMode::RightTop: newMax.x = mouseUv.x; newMin.y = mouseUv.y; break;
			case RegionDragMode::LeftBottom: newMin.x = mouseUv.x; newMax.y = mouseUv.y; break;
			case RegionDragMode::RightBottom: newMax = mouseUv; break;
			case RegionDragMode::Move:
			{
				const float width = startMax.x - startMin.x;
				const float height = startMax.y - startMin.y;
				newMin.x = std::clamp(startMin.x + (mouseUv.x - startMouseUv.x), 0.0f, std::max(0.0f, 1.0f - width));
				newMin.y = std::clamp(startMin.y + (mouseUv.y - startMouseUv.y), 0.0f, std::max(0.0f, 1.0f - height));
				newMax.x = newMin.x + width;
				newMax.y = newMin.y + height;
				break;
			}
			default:
				newMin = startMouseUv;
				newMax = mouseUv;
				break;
			}
		}

		// 画像の上で UV 範囲をドラッグで選ぶ。範囲が変わったら true。
		static bool DrawTextureRegionPicker(const char* id, const Texture* texture, DirectX::XMFLOAT2& minUv, DirectX::XMFLOAT2& maxUv);


		void ApplyMaterialSettingsToPart(ModelData::MeshPart& part, const PartMaterialOverride& ov)
		{
			const bool applySurface = ov.overrideSurfaceSettings || ov.overrideMaterialSettings;
			const bool applyPom = ov.overridePomSettings || ov.overrideMaterialSettings;
			const bool applyDetailUv = ov.overrideDetailUvSettings || ov.overrideMaterialSettings;
			const bool applyTextureRegion = ov.overrideTextureRegionSettings || ov.overrideMaterialSettings;

			if (applyTextureRegion)
			{
				DirectX::XMFLOAT2 minUv = ov.textureUvMin;
				DirectX::XMFLOAT2 maxUv = ov.textureUvMax;
				if (ov.textureRepeatEnabled)
				{
					// タイル時はWrap samplerで連続させるため画像全体を使う。Crop値は保持し、Repeat OFFで再び有効になる。
					minUv = { 0.0f, 0.0f };
					maxUv = { 1.0f, 1.0f };
				}
				else
				{
					NormalizeTextureUvRegion(minUv, maxUv);
				}
				part.material.SetTextureUvRegion(minUv, maxUv);
				part.material.SetTextureUvRotationRadians(DirectX::XMConvertToRadians(ov.textureUvRotationDegrees));
				part.material.SetTextureUvFlip(ov.textureFlipX, ov.textureFlipY);
				part.material.SetTextureUvRepeat(
					ov.textureRepeatEnabled,
					static_cast<unsigned int>(std::clamp(ov.textureRepeatX, 1, 128)),
					static_cast<unsigned int>(std::clamp(ov.textureRepeatY, 1, 128)));
				part.material.SetBaseTextureBrightness(std::clamp(ov.baseTextureBrightness, 0.0f, 16.0f));
			}

			if (applySurface)
			{
				const float metallic = std::clamp(ov.metallic, 0.0f, 1.0f);
				const float roughness = std::clamp(ov.roughness, 0.02f, 1.0f);
				const float ior = std::clamp(ov.ior, 1.0f, 3.0f);
				const float specularStrength = std::clamp(ov.specularStrength, 0.0f, 2.0f);
				const float aoStrength = std::clamp(ov.aoStrength, 0.0f, 2.0f);
				const float clearcoat = std::clamp(ov.clearcoat, 0.0f, 1.0f);
				const float transmission = std::clamp(ov.transmission, 0.0f, 1.0f);
				const float emissiveIntensity = std::clamp(ov.emissiveIntensity, 0.0f, 50.0f);

				part.material.SetBaseColorFactor(ov.baseColorFactor);
				part.material.SetMetallic(metallic);
				part.material.SetRoughness(roughness);
				part.material.SetIOR(ior);
				part.material.SetSpecularStrength(specularStrength);
				part.material.SetAOStrength(aoStrength);
				part.material.SetClearcoat(clearcoat);
				part.material.SetTransmission(transmission);
				part.material.SetEmissive({
					ov.emissiveColor.x * emissiveIntensity,
					ov.emissiveColor.y * emissiveIntensity,
					ov.emissiveColor.z * emissiveIntensity });

				const int shadingIndex = std::clamp(ov.shadingModel,
					static_cast<int>(Material::ShadingModel::Inherit),
					static_cast<int>(Material::ShadingModel::Bright));
				part.material.SetShadingModel(static_cast<Material::ShadingModel>(shadingIndex));
				part.material.SetTransparent(ov.transparent);
				part.material.SetAxisFade(
					std::clamp(ov.axisFadeMode, 0, 5),
					ov.axisFadeStart,
					ov.axisFadeEnd,
					std::clamp(ov.axisFadeCurve, 0.05f, 8.0f),
					std::clamp(ov.axisFadeMinAlpha, 0.0f, 1.0f));
			}

			if (ov.forceWhiteBaseColor)
			{
				auto whiteColor = part.material.GetBaseColorFactor();
				whiteColor.x = 1.0f;
				whiteColor.y = 1.0f;
				whiteColor.z = 1.0f;
				part.material.SetBaseColorFactor(whiteColor);
			}

			if (applyDetailUv)
			{
				const float normalStrength = std::clamp(ov.normalStrength, 0.0f, 3.0f);
				part.material.SetNormalMapStrength(normalStrength);
				const int detailUvMode = std::max(0, ov.detailUvMapMode);
				part.material.SetDetailUvMapMode(static_cast<unsigned int>(detailUvMode));
				// Shared Sheet (World XZ/XY/YZ) は全モデルで連続するタイル投影。
				// 古い保存データがClamp=trueでも端の画素を引き延ばさないようWrapを強制する。
				const bool isSharedSheetMode = detailUvMode >= 3 && detailUvMode <= 5;
				part.material.SetDetailUvClampToEdge(isSharedSheetMode ? false : ov.detailUvClampToEdge);
				part.material.SetDetailUvTransform(ov.detailUvScale, ov.detailUvOffset, ov.detailUvScrollSpeed);
			}

			if (applyTextureRegion && ov.textureRepeatEnabled)
			{
				// Material repeat中はNormal/Height/POMもWrapへ揃える。
				part.material.SetDetailUvClampToEdge(false);

				// Mesh UVは共通UV側ですでにrepeat済み。Local/World投影だけDetail UV scaleへ
				// repeat回数を反映し、POM/Normal/HeightもBase/PBR mapと同じ密度にする。
				if (part.material.GetDetailUvMapMode() != 0u)
				{
					const float repeatX = static_cast<float>(std::clamp(ov.textureRepeatX, 1, 128));
					const float repeatY = static_cast<float>(std::clamp(ov.textureRepeatY, 1, 128));
					DirectX::XMFLOAT2 repeatedDetailScale = ov.detailUvScale;
					repeatedDetailScale.x *= repeatX;
					repeatedDetailScale.y *= repeatY;
					part.material.SetDetailUvTransform(repeatedDetailScale, ov.detailUvOffset, ov.detailUvScrollSpeed);
				}
			}

			if (applyPom)
			{
				const float heightScale = std::clamp(ov.pomHeightScale, 0.0f, 0.03f);
				float minLayers = std::clamp(ov.pomMinLayers, 1.0f, 64.0f);
				float maxLayers = std::clamp(ov.pomMaxLayers, 1.0f, 64.0f);
				if (maxLayers < minLayers) maxLayers = minLayers;
				const float maxOffset = std::clamp(ov.pomMaxTexCoordOffset, 0.0f, 0.02f);

				part.material.SetParallaxHeightScale(heightScale);
				part.material.SetParallaxLayerRange(minLayers, maxLayers);
				part.material.SetParallaxMaxTexCoordOffset(maxOffset);
				part.material.EnableParallaxOcclusion(ov.enablePOM && part.material.GetHeightTexture() != nullptr);
			}
		}

		bool ApplyMaterialSettingsOnly()
		{
			bool hasAnyOverride = false;
			for (const auto& ov : m_partOverrides)
			{
				if (HasAnyMaterialSettingOverride(ov))
				{
					hasAnyOverride = true;
					break;
				}
			}

			if (!hasAnyOverride)
			{
				return true;
			}

			auto data = EnsureEditableModelData();
			if (!data)
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			auto& parts = data->GetMeshPartsMutable();
			EnsurePartOverrideSize(parts.size());

			for (size_t i = 0; i < parts.size(); ++i)
			{
				if (HasAnyMaterialSettingOverride(m_partOverrides[i]))
				{
					ApplyMaterialSettingsToPart(parts[i], m_partOverrides[i]);
				}
			}

			return true;
		}

		bool ApplyPartOverride(
			ModelData::MeshPart& part,
			const PartMaterialOverride& ov,
			std::unordered_map<std::string, std::shared_ptr<Texture>>& loadedTextureCache)
		{
			auto getOrLoadTexture = [&](const std::string& inTexPath) -> std::shared_ptr<Texture>
			{
				const std::string texPath = NormalizeSlashes(inTexPath);
				if (texPath.empty() || !IsSupportedTexturePath(texPath)) return {};

				auto found = loadedTextureCache.find(texPath);
				if (found != loadedTextureCache.end())
				{
					return found->second;
				}

				auto loaded = LoadTextureFromAssetsCache(texPath);
				if (!loaded)
				{
					return {};
				}

				loadedTextureCache.emplace(texPath, loaded);
				return loaded;
			};

			bool ok = true;

			if (!ov.baseColorTexturePath.empty())
			{
				auto loaded = getOrLoadTexture(ov.baseColorTexturePath);
				ok = (loaded && ApplySingleTextureOverride(part.baseOverrideTexture, part.material, *loaded, 0)) && ok;
			}
			if (!ov.normalTexturePath.empty())
			{
				auto loaded = getOrLoadTexture(ov.normalTexturePath);
				ok = (loaded && ApplySingleTextureOverride(part.normalOverrideTexture, part.material, *loaded, 1)) && ok;
			}
			if (!ov.heightTexturePath.empty())
			{
				auto loaded = getOrLoadTexture(ov.heightTexturePath);
				ok = (loaded && ApplySingleTextureOverride(part.heightOverrideTexture, part.material, *loaded, 2)) && ok;
			}

			if (HasAnyMaterialSettingOverride(ov))
			{
				ApplyMaterialSettingsToPart(part, ov);
			}

			return ok;
		}

		bool ApplyAllMaterialOverrides()
		{
			bool hasAnyOverride = false;
			for (const auto& ov : m_partOverrides)
			{
				if (NeedsOverrideApplication(ov))
				{
					hasAnyOverride = true;
					break;
				}
			}

			if (!hasAnyOverride)
			{
				m_editorLastTextureLoadFailed = false;
				return true;
			}

			auto data = EnsureEditableModelData();
			if (!data)
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			auto& parts = data->GetMeshPartsMutable();
			EnsurePartOverrideSize(parts.size());

			bool ok = true;
			std::unordered_map<std::string, std::shared_ptr<Texture>> loadedTextureCache;
			loadedTextureCache.reserve(parts.size() * 3);

			// 少数のユニークなテクスチャだけをまとめてアップロードする。以前は各パーツが同じ
			// 画像を別々にアップロードし、upload-command ring をすぐ使い切って入力が止まりやすかった。
			auto& dev = Dx12Device::Instance();
			const bool alreadyBatching = dev.IsUploadBatchActive();
			if (!alreadyBatching) dev.BeginUploadBatch();

			for (size_t i = 0; i < parts.size(); ++i)
			{
				ok = ApplyPartOverride(parts[i], m_partOverrides[i], loadedTextureCache) && ok;
			}

			if (!alreadyBatching) dev.EndUploadBatch();

			InvalidateMaterialDescriptorTables();
			m_editorLastTextureLoadFailed = !ok;
			return ok;
		}

		static void RestoreTextureSlotToOriginal(ModelData::MeshPart& part, int slot)
		{
			switch (slot)
			{
			case 0:
				if (part.texture.GetSrvGpuHandle().ptr != 0)
				{
					part.material.SetBaseColorTexture(&part.texture);
				}
				else
				{
					part.material.SetBaseColorTexture(nullptr);
				}
				break;

			case 1:
				if (part.normalTexture.GetSrvGpuHandle().ptr != 0)
				{
					part.material.SetNormalTexture(&part.normalTexture);
				}
				else
				{
					part.material.SetNormalTexture(nullptr);
				}
				break;

			case 2:
				if (part.heightTexture.GetSrvGpuHandle().ptr != 0)
				{
					part.material.SetHeightTexture(&part.heightTexture);
				}
				else
				{
					part.material.SetHeightTexture(nullptr);
				}
				part.material.EnableParallaxOcclusion(false);
				break;

			default:
				break;
			}
		}

		bool RestoreTextureSlotForSelection(int slot)
		{
			auto data = GetModelDataShared();
			if (!data)
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			auto& parts = data->GetMeshPartsMutable();
			EnsurePartOverrideSize(parts.size());

			auto restoreOne = [&](size_t i)
			{
				if (i >= parts.size()) return;
				RestoreTextureSlotToOriginal(parts[i], slot);
				if (i < m_partOverrides.size() && HasAnyMaterialSettingOverride(m_partOverrides[i]))
				{
					ApplyMaterialSettingsToPart(parts[i], m_partOverrides[i]);
				}
			};

			if (m_editorTextureTargetPart < 0)
			{
				for (size_t i = 0; i < parts.size(); ++i)
				{
					restoreOne(i);
				}
			}
			else if (m_editorTextureTargetPart < static_cast<int>(parts.size()))
			{
				restoreOne(static_cast<size_t>(m_editorTextureTargetPart));
			}

			InvalidateMaterialDescriptorTables();
			m_editorLastTextureLoadFailed = false;
			return true;
		}

		template<class Fn>
		void ForEachSelectedPartOverride(Fn&& fn)
		{
			auto data = GetModelDataShared();
			if (!data) return;

			EnsurePartOverrideSize(data->GetMeshParts().size());

			if (m_editorTextureTargetPart < 0)
			{
				for (size_t i = 0; i < m_partOverrides.size(); ++i)
				{
					fn(m_partOverrides[i], i);
				}
			}
			else if (m_editorTextureTargetPart < static_cast<int>(m_partOverrides.size()))
			{
				fn(m_partOverrides[(size_t)m_editorTextureTargetPart], (size_t)m_editorTextureTargetPart);
			}
		}

		bool ApplyTextureOverrideToSelection(int slot, const std::string& inTexPath)
		{
			const std::string texPath = MakePortableTexturePathForStore(inTexPath);
			if (texPath.empty() || !IsSupportedTexturePath(texPath))
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			auto data = EnsureEditableModelData();
			if (!data)
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			auto& parts = data->GetMeshPartsMutable();
			EnsurePartOverrideSize(parts.size());
			if (parts.empty())
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			std::vector<size_t> targetIndices;
			if (m_editorTextureTargetPart < 0)
			{
				targetIndices.reserve(parts.size());
				for (size_t i = 0; i < parts.size(); ++i) targetIndices.push_back(i);
			}
			else if (m_editorTextureTargetPart < static_cast<int>(parts.size()))
			{
				targetIndices.push_back(static_cast<size_t>(m_editorTextureTargetPart));
			}

			if (targetIndices.empty())
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			auto loadedTexture = LoadTextureFromAssetsCache(texPath);
			if (!loadedTexture)
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}

			for (size_t i : targetIndices)
			{
				auto& ov = m_partOverrides[i];
				switch (slot)
				{
				case 0:
					ov.baseColorTexturePath = texPath;
					ApplySingleTextureOverride(parts[i].baseOverrideTexture, parts[i].material, *loadedTexture, 0);
					break;
				case 1:
					ov.normalTexturePath = texPath;
					ApplySingleTextureOverride(parts[i].normalOverrideTexture, parts[i].material, *loadedTexture, 1);
					break;
				case 2:
					ov.heightTexturePath = texPath;
					ApplySingleTextureOverride(parts[i].heightOverrideTexture, parts[i].material, *loadedTexture, 2);
					break;
				default:
					break;
				}

				if (HasAnyMaterialSettingOverride(ov))
				{
					ApplyMaterialSettingsToPart(parts[i], ov);
				}
			}

			m_editorLastTexturePath = texPath;
			m_editorLastTextureLoadFailed = false;
			InvalidateMaterialDescriptorTables();
			return true;
		}

		bool ReloadModelFromCurrentPath()
		{
			if (path.empty()) return false;
			return LoadModelFromPath(path);
		}

		bool ApplyTextureToMeshParts(const std::string& inTexPath, int targetPart)
		{
			try
			{
				auto data = GetModelDataShared();
				if (!data)
				{
					m_editorLastTextureLoadFailed = true;
					return false;
				}

				const std::string texPath = MakePortableTexturePathForStore(inTexPath);
				if (texPath.empty() || !IsSupportedTexturePath(texPath))
				{
					m_editorLastTextureLoadFailed = true;
					return false;
				}

				auto& parts = data->GetMeshPartsMutable();
				if (parts.empty())
				{
					m_editorLastTextureLoadFailed = true;
					return false;
				}

				auto applyOne = [&](size_t i) -> bool
					{
						if (i >= parts.size()) return false;

						// モデル本来のbase textureは壊さず、上書き用スロットを使う。
						const std::string loadPath = ResolveTexturePathForLoad(texPath);
						if (loadPath.empty() || !parts[i].baseOverrideTexture.LoadFromFile(loadPath))
							return false;

						parts[i].material.SetBaseColorTexture(&parts[i].baseOverrideTexture);
						return true;
					};

				bool ok = false;
				if (targetPart < 0)
				{
					bool allOk = true;
					for (size_t i = 0; i < parts.size(); ++i)
					{
						if (!applyOne(i)) allOk = false;
					}
					ok = allOk;
				}
				else
				{
					ok = applyOne((size_t)targetPart);
				}

				m_editorLastTextureLoadFailed = !ok;
				if (ok) m_editorLastTexturePath = texPath;
				return ok;
			}
			catch (...)
			{
				m_editorLastTextureLoadFailed = true;
				return false;
			}
		}

		// 完成済み ModelData を、キーごとに弱参照で共有するキャッシュ。誰も使わなくなれば自然に消える。
		struct PreparedModelDataCache
		{
			std::mutex mutex;
			std::unordered_map<std::string, std::weak_ptr<ModelData>> entries;

			std::shared_ptr<ModelData> Find(const std::string& key)
			{
				std::lock_guard<std::mutex> lock(mutex);
				auto it = entries.find(key);
				if (it == entries.end()) return nullptr;
				std::shared_ptr<ModelData> data = it->second.lock();
				if (!data) entries.erase(it);
				return data;
			}

			void Store(std::string key, const std::shared_ptr<ModelData>& data)
			{
				std::lock_guard<std::mutex> lock(mutex);
				entries[std::move(key)] = data;
			}
		};

		// Animation Source の取り込み設定をキャッシュキーへ足す。
		void AppendAnimationImportKey(std::string& key, const std::string& animationPath, float translationScale) const
		{
			key += "|anim=" + animationPath;
			key += animationSourceReplaceExisting ? "|r1" : "|r0";
			key += animationSourceIncludeTranslation ? "|t1" : "|t0";
			key += animationSourceIncludeScale ? "|s1" : "|s0";
			key += animationSourceKeepRootMotion ? "|k1" : "|k0";
			key += animationSourceSimplifyNames ? "|n1" : "|n0";
			key += animationSourceAutoTranslationScale ? "|a1" : "|a0";
			key += "|scale=" + std::to_string(translationScale);
		}

		bool LoadModelFromPath(const std::string& inPath)
		{
			try
			{
				const std::string normalized = MakePortableAssetPathForStore(inPath);
				if (!IsSupportedModelPath(normalized))
				{
					m_editorLastLoadFailed = true;
					return false;
				}

				const std::string loadPath = ResolveAssetPathForLoad(normalized);
				auto loaded = AssetsDX12::Instance().LoadModel(Win32PathUtils::Utf8ToFsPath(loadPath.empty() ? normalized : loadPath));
				if (!loaded)
				{
					m_editorLastLoadFailed = true;
					return false;
				}

				path = normalized;
				model = loaded;
				m_editorLastLoadFailed = false;
				m_editorLastTextureLoadFailed = false;
				m_animationSourceLoaded = false;
				m_animationImportReport = {};
				if (!animationSourcePath.empty()) ApplyAnimationSourceToLoadedModel(normalized, loaded);

				auto finalData = GetModelDataShared();
				const auto& anims = finalData ? finalData->GetAnimations() : loaded->GetAnimations();
				if (anims.empty())
				{
					m_editorSelectedAnimationIndex = -1;
				}
				else if (m_editorSelectedAnimationIndex < 0 || m_editorSelectedAnimationIndex >= (int)anims.size())
				{
					m_editorSelectedAnimationIndex = 0;
				}
				RefreshAnimationReferences();
				if (m_animationSourceLoaded && !HasConfiguredAutoMotion()) AutoAssignHumanoidMotions();
				ResetAutoMotionRuntime();

				if (drawPhase == DrawPhase3D::None) drawPhase = DrawPhase3D::Lit;

				SyncPartOverridesFromLoadedModel();
				ApplyMaterialOverridesForLoadedModel(normalized);
				return true;
			}
			catch (...)
			{
				m_editorLastLoadFailed = true;
				return false;
			}
		}

		// 保存済みAnimation Setがある場合、同じModel + Animation Source + Import設定を
		// Scene内の複数Entityや次のSceneで毎回deep-copy/importしない。
		// 完成済みModelDataは共有し、Material編集が必要になったEntityだけ
		// EnsureEditableModelData()でcopy-on-writeする。
		void ApplyAnimationSourceToLoadedModel(const std::string& normalizedModelPath, const std::shared_ptr<ModelData>& loaded)
		{
			const std::string normalizedAnimation = MakePortableAssetPathForStore(animationSourcePath);
			const std::string resolvedAnimation = ResolveAssetPathForLoad(normalizedAnimation);
			ModelData::AnimationImportOptions options;
			options.replaceExisting = animationSourceReplaceExisting;
			options.includeTranslation = animationSourceIncludeTranslation;
			options.includeRotation = true;
			options.includeScale = animationSourceIncludeScale;
			options.keepRootMotion = animationSourceKeepRootMotion;
			options.simplifyClipNames = animationSourceSimplifyNames;
			options.overwriteDuplicateNames = true;
			options.autoTranslationScale = animationSourceAutoTranslationScale;
			options.translationScale = std::clamp(animationSourceTranslationScale, 0.0001f, 10000.0f);

			std::string preparedKey = normalizedModelPath;
			AppendAnimationImportKey(preparedKey, normalizedAnimation, options.translationScale);

			static PreparedModelDataCache s_preparedAnimationModelCache;
			std::shared_ptr<ModelData> prepared = s_preparedAnimationModelCache.Find(preparedKey);
			if (!prepared)
			{
				// replaceExisting=trueなら元clipを直後に捨てるため、巨大Animationをcloneしない。
				prepared = std::make_shared<ModelData>(*loaded, !options.replaceExisting);
				ModelData::AnimationImportReport report{};
				if (!prepared->ImportAnimationsFromGltf(
					resolvedAnimation.empty() ? normalizedAnimation : resolvedAnimation, options, &report))
				{
					m_animationImportReport = report;
					m_animationSourceLoaded = false;
					return;
				}
				s_preparedAnimationModelCache.Store(preparedKey, prepared);
			}

			model = prepared;
			animationSourcePath = normalizedAnimation;
			m_animationSourceLoaded = true;
		}

		bool HasConfiguredAutoMotion() const
		{
			for (const auto* slot : { &autoMotionIdle, &autoMotionWalk, &autoMotionRun, &autoMotionJump, &autoMotionFall, &autoMotionLand })
			{
				if (!slot->motionName.empty() || slot->motionIndex >= 0) return true;
			}
			return false;
		}

		// Part ごとの Material 上書きを反映する。Scene 読み込み時に同じ上書きの組み合わせが既に作られていれば、
		// その ModelData を共有してテクスチャ読み込みと複製を省く。
		void ApplyMaterialOverridesForLoadedModel(const std::string& normalizedModelPath)
		{
			const bool hasMaterialVariant = std::any_of(m_partOverrides.begin(), m_partOverrides.end(),
				[](const auto& ov) { return NeedsOverrideApplication(ov); });
			if (!hasMaterialVariant || m_sceneLoadMaterialVariantSignature.empty())
			{
				ApplyAllMaterialOverrides();
				return;
			}

			std::string variantKey = normalizedModelPath;
			AppendAnimationImportKey(variantKey, animationSourcePath, animationSourceTranslationScale);
			variantKey += "|material=" + m_sceneLoadMaterialVariantSignature;

			static PreparedModelDataCache s_preparedMaterialVariantCache;
			if (std::shared_ptr<ModelData> cachedVariant = s_preparedMaterialVariantCache.Find(variantKey))
			{
				model = cachedVariant;
				m_editorLastTextureLoadFailed = false;
				return;
			}
			if (ApplyAllMaterialOverrides())
			{
				if (auto preparedVariant = GetModelDataShared()) s_preparedMaterialVariantCache.Store(std::move(variantKey), preparedVariant);
			}
		}

		bool LoadLodModelFromPath(int lodIndex, const std::string& inPath)
		{
			if (lodIndex <= 0)
			{
				return LoadModelFromPath(inPath);
			}
			if (lodIndex > 2) return false;

			try
			{
				const std::string normalized = MakePortableAssetPathForStore(inPath);
				if (!IsSupportedModelPath(normalized)) return false;

				const std::string loadPath = ResolveAssetPathForLoad(normalized);
				auto loaded = AssetsDX12::Instance().LoadModel(Win32PathUtils::Utf8ToFsPath(loadPath.empty() ? normalized : loadPath));
				if (!loaded) return false;

				if (lodIndex == 1)
				{
					lod1Path = normalized;
					lod1Model = loaded;
				}
				else
				{
					lod2Path = normalized;
					lod2Model = loaded;
				}
				return true;
			}
			catch (...)
			{
				return false;
			}
		}

		void ClearLodModel(int lodIndex)
		{
			if (lodIndex == 1)
			{
				lod1Path.clear();
				lod1Model = std::monostate{};
			}
			else if (lodIndex == 2)
			{
				lod2Path.clear();
				lod2Model = std::monostate{};
			}
			m_runtimeSelectedLod = ResolveAvailableLod(m_runtimeSelectedLod);
			m_runtimeDrawLod = m_runtimeSelectedLod;
			m_runtimeLodMessage = "LOD model cleared";
		}

		bool HasLodModel(int lodIndex) const
		{
			if (lodIndex <= 0) return HasModel();
			if (lodIndex == 1) return !std::holds_alternative<std::monostate>(lod1Model);
			if (lodIndex == 2) return !std::holds_alternative<std::monostate>(lod2Model);
			return false;
		}

		void EnsureLodModelsLoaded()
		{
			if (!lod1Path.empty() && !HasLodModel(1))
			{
				LoadLodModelFromPath(1, lod1Path);
			}
			if (!lod2Path.empty() && !HasLodModel(2))
			{
				LoadLodModelFromPath(2, lod2Path);
			}
		}

		const ModelHandle& GetLodModelHandle(int lodIndex) const
		{
			if (lodIndex == 1) return lod1Model;
			if (lodIndex == 2) return lod2Model;
			return model;
		}

		int ResolveAvailableLod(int requestedLod) const
		{
			int lod = std::clamp(requestedLod, 0, 2);
			for (int i = lod; i >= 0; --i)
			{
				if (HasLodModel(i)) return i;
			}
			return 0;
		}

		int SelectModelLod(float cameraDistance, bool shadowPass)
		{
			EnsureLodModelsLoaded();
			m_runtimeLodCameraDistance = cameraDistance;
			m_runtimeRequestedLod = 0;
			m_runtimeDrawLod = 0;
			m_runtimeLodFallback = false;

			if (!enableModelLod)
			{
				m_runtimeSelectedLod = 0;
				m_runtimeLodMessage = "model-switch LOD disabled";
				return 0;
			}

			int requested = 0;
			if (forcedLod >= 0)
			{
				requested = std::clamp(forcedLod, 0, 2);
			}
			else
			{
				const float d1 = (std::max)(0.0f, lod1Distance);
				const float d2 = (std::max)(d1 + 0.01f, lod2Distance);
				const float h = (std::max)(0.0f, lodHysteresis);
				requested = std::clamp(m_runtimeSelectedLod, 0, 2);

				if (requested <= 0)
				{
					if (cameraDistance >= d2) requested = 2;
					else if (cameraDistance >= d1) requested = 1;
				}
				else if (requested == 1)
				{
					if (cameraDistance >= d2) requested = 2;
					else if (cameraDistance < d1 - h) requested = 0;
				}
				else
				{
					if (cameraDistance < d1 - h) requested = 0;
					else if (cameraDistance < d2 - h) requested = 1;
				}
			}

			const int stableSelected = ResolveAvailableLod(requested);
			int drawRequested = stableSelected;
			if (shadowPass)
			{
				drawRequested += static_cast<int>(std::lround(shadowLodBias));
			}

			const int drawSelected = ResolveAvailableLod(drawRequested);
			m_runtimeRequestedLod = requested;
			m_runtimeSelectedLod = stableSelected;
			m_runtimeDrawLod = drawSelected;
			m_runtimeLodFallback = (requested != stableSelected) || (drawRequested != drawSelected);

			char msg[256]{};
			std::snprintf(
				msg,
				sizeof(msg),
				"request=LOD%d selected=LOD%d draw=LOD%d distance=%.2f%s",
				requested,
				stableSelected,
				drawSelected,
				cameraDistance,
				m_runtimeLodFallback ? " fallback" : "");
			m_runtimeLodMessage = msg;
			return drawSelected;
		}

		int SelectMeshletHierarchyLod(float cameraDistance, bool shadowPass)
		{
			m_runtimeRequestedMeshletLod = 0;
			m_runtimeMeshletLod = 0;

			if (!enableMeshletHierarchyLod)
			{
				return 0;
			}

			int requested = 0;
			if (forcedMeshletLod >= 0)
			{
				requested = std::clamp(forcedMeshletLod, 0, 2);
			}
			else
			{
				const float d1 = (std::max)(0.0f, meshletLod1Distance);
				const float d2 = (std::max)(d1 + 0.01f, meshletLod2Distance);
				const float h = (std::max)(0.0f, meshletLodHysteresis);
				requested = std::clamp(m_runtimeMeshletLod, 0, 2);

				if (requested <= 0)
				{
					if (cameraDistance >= d2) requested = 2;
					else if (cameraDistance >= d1) requested = 1;
				}
				else if (requested == 1)
				{
					if (cameraDistance >= d2) requested = 2;
					else if (cameraDistance < d1 - h) requested = 0;
				}
				else
				{
					if (cameraDistance < d1 - h) requested = 0;
					else if (cameraDistance < d2 - h) requested = 1;
				}
			}

			int drawLod = requested;
			if (shadowPass)
			{
				drawLod += static_cast<int>(std::lround(shadowLodBias));
			}
			drawLod = std::clamp(drawLod, 0, 2);
			m_runtimeRequestedMeshletLod = requested;
			m_runtimeMeshletLod = drawLod;
			return drawLod;
		}

		DirectX::XMFLOAT4 GetCurrentLodDrawColor(const DirectX::XMFLOAT4& baseColor, bool visualPass) const
		{
			if (!visualPass || !enableLodDebugTint || (!enableModelLod && !enableMeshletHierarchyLod))
			{
				return baseColor;
			}

			DirectX::XMFLOAT4 out = baseColor;
			switch (std::clamp(enableMeshletHierarchyLod ? m_runtimeMeshletLod : m_runtimeDrawLod, 0, 2))
			{
			case 1:
				out.x *= 1.0f;
				out.y *= 0.86f;
				out.z *= 0.35f;
				break;
			case 2:
				out.x *= 0.35f;
				out.y *= 0.70f;
				out.z *= 1.0f;
				break;
			default:
				break;
			}
			return out;
		}

		bool IsLodDebugTintEnabled() const { return enableLodDebugTint; }
		int GetRuntimeDrawLod() const { return m_runtimeDrawLod; }

		const ModelHandle& SelectModelForDraw(float cameraDistance, bool shadowPass, StandardShader& shader)
		{
			const int selectedModelLod = SelectModelLod(cameraDistance, shadowPass);
			const int selectedMeshletLod = SelectMeshletHierarchyLod(cameraDistance, shadowPass);

			float distances[3] = { 0.0f, meshletLod1Distance, meshletLod2Distance };
			if (!enableMeshletHierarchyLod)
			{
				distances[1] = lod1Distance;
				distances[2] = lod2Distance;
			}

			char note[256]{};
			std::snprintf(
				note,
				sizeof(note),
				"modelLOD=%d meshletLOD=%d distance=%.2f shadow=%s%s",
				selectedModelLod,
				selectedMeshletLod,
				cameraDistance,
				shadowPass ? "yes" : "no",
				enableMeshletHierarchyLod ? " meshlet-hierarchy" : " model-switch-only");

			shader.SetMeshShaderLodSelectionForNextDraw(
				static_cast<uint32_t>(selectedMeshletLod),
				forcedMeshletLod >= 0 ? static_cast<uint32_t>(std::clamp(forcedMeshletLod, 0, 2)) : UINT32_MAX,
				shadowLodBias,
				distances,
				enableMeshletHierarchyLod ? meshletLodHysteresis : lodHysteresis,
				note);
			return GetLodModelHandle(selectedModelLod);
		}

		void SetEditorContext(World* world, Entity entity)
		{
			m_editorWorld = world;
			m_editorEntity = entity;
		}

		void ClearEditorContext()
		{
			m_editorWorld = nullptr;
			m_editorEntity = {};
		}

		void SaveData(Json& json) const override;
		void LoadData(const Json& json) override;
		// LoadData の区画。
		void LoadAmbientVisualSettings(const Json& json);
		void LoadLodSettings(const Json& json);
		void LoadAnimationSettings(const Json& json);
		void ResetLodRuntime();
		void LoadPartOverrides(const Json& json);
		void ExposeToEditor() override;

		// ExposeToEditorのタブ本体。1タブ=1関数にして、
		// どのUIがどのタブに属するかをファイル上でも分かるようにする。
		void EditorSection_Material();
		// EditorSection_Material の区画。モデルを読み直した時に true を返すものは、呼び出し側で描画を終える。
		void EditorMaterial_PartList(const std::shared_ptr<ModelData>& data);
		std::string EditorMaterial_TargetPart(const std::shared_ptr<ModelData>& data);
		bool EditorMaterial_SharedPom(const std::shared_ptr<ModelData>& data, const PartMaterialOverride& currentView, const std::string& preview);
		void EditorMaterial_Overview(const std::string& preview, const PartMaterialOverride& currentView);
		bool EditorMaterial_Surface(const PartMaterialOverride& currentView);
		void EditorMaterial_SurfaceValues(const PartMaterialOverride& currentView);
		bool EditorMaterial_SurfacePresets();
		bool EditorMaterial_TextureOverrides(const std::shared_ptr<ModelData>& data, const PartMaterialOverride& currentView, bool pomEnabled);
		// Texture Overrides の UV 範囲・タイリング・向き。
		bool EditorTexture_UvControls(const std::vector<ModelData::MeshPart>& parts, const PartMaterialOverride& currentView);
		void EditorTexture_SourceRange(const std::vector<ModelData::MeshPart>& parts, const PartMaterialOverride& currentView);
		void EditorTexture_RegionPresets();
		bool EditorTexture_Repeat(const PartMaterialOverride& currentView);
		void EditorTexture_Orientation(const PartMaterialOverride& currentView);
		const Texture* ResolveRegionPreviewTexture(const std::vector<ModelData::MeshPart>& parts) const;
		void ApplyTextureRegion(DirectX::XMFLOAT2 minUv, DirectX::XMFLOAT2 maxUv);
		void ApplyTextureRepeat(int x, int y);
		void ApplyTextureOrientation(float rotationDegrees, bool flipX, bool flipY, float brightness);
		void ApplyTextureDisplayPreset(int presetIndex, float brightness);
		static float SnapTextureRotationDegrees(float degrees);
		static int TextureDisplayPresetIndex(float rotationDegrees, bool flipX, bool flipY);
		void EditorMaterial_DetailUv(const PartMaterialOverride& currentView);
		void EditorDetailUv_Mapping(const PartMaterialOverride& currentView);
		void EditorDetailUv_Transform(const PartMaterialOverride& currentView);
		void EditorDetailUv_QuickActions();
		template <class Edit>
		void EditSelectedDetailUv(Edit&& edit);
		void EditorMaterial_Pom(const std::shared_ptr<ModelData>& data, const PartMaterialOverride& currentView, bool pomEnabled);
		bool EditorMaterial_Reset();
		void ResetMaterialOverrides(bool allParts);
		// マテリアル編集の補助。
		static void CopySurfaceFromMaterial(PartMaterialOverride& ov, const Material& mat);
		PartMaterialOverride& BeginPartSurfaceEdit(const std::vector<ModelData::MeshPart>& parts, size_t index);
		PartMaterialOverride GetEffectiveOverrideForSelection(const ModelData& data) const;
		static const std::string& GetOverrideTexturePath(const PartMaterialOverride& ov, int kind);
		std::string GetSelectionTexturePathSummary(int kind) const;
		void ClearTexturePathFromSelection(int kind);
		void ApplySurfacePresetToSelection(const DirectX::XMFLOAT4& baseColor, float metallicValue, float roughnessValue,
			float iorValue, float specularValue, float aoValue, float clearcoatValue, float transmissionValue,
			const DirectX::XMFLOAT3& emissiveColorValue, float emissiveIntensityValue, Material::ShadingModel shadingModelValue);
		bool DrawTextureSlotEditor(const char* treeLabel, const char* statusLabel, int kind,
			const char* emptyText, bool enabledControls = true, const char* disabledMessage = nullptr);
		void EditorSection_Animation();
		// Animation セクションの区画。
		void EditorAnimation_SourceSection();
		void EditorAnimation_PreviewControls(const std::vector<ModelData::AnimationClip>& anims);
		void EditorAnimation_AutoLocomotion(const std::vector<ModelData::AnimationClip>& anims);
		void DrawAutoMotionSlot(const char* label, AutoMotionSlot& slot, const std::vector<ModelData::AnimationClip>& anims);
		void EditorAnimation_MotionCues(const std::vector<ModelData::AnimationClip>& anims);
		bool DrawMotionCueEditor(MotionCue& cue, const std::vector<ModelData::AnimationClip>& anims);
		static std::string AnimationClipLabel(const std::vector<ModelData::AnimationClip>& anims, int index);
		static bool DrawAnimationClipCombo(const char* label, const std::vector<ModelData::AnimationClip>& anims, int currentIndex,
			const char* emptyPreview, bool allowNone, bool showDuration, int& outIndex);
		void EditorSection_Lod();
		void EditorSection_Render();
	};
}
// 後方互換用の型エイリアス。新しいコードでは cmp_ModelRenderer を使う。
namespace ECS { using ModelRendererComponent = cmp_ModelRenderer; }
