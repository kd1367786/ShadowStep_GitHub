#pragma once

#include "Scr/Common/Render/cmp_ModelRenderer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <limits>
#include <sstream>
#include <memory>
#include <numeric>
#include <string>
#include <unordered_map>
#include <vector>

#include <magic_enum.hpp>

namespace ECS
{
	// cmp_ModelRenderer の派生版。
	// メッシュ分割は設定変更時だけCPUで静的VB/IBを作り直し、風・波の揺れは頂点シェーダーで行う。
	struct cmp_DeformableModelRenderer : public cmp_ModelRenderer
	{
		enum class DeformMode : int
		{
			None = 0,
			Wind = 1,
			Wave = 2,
			WindAndWave = 3,
		};

		static constexpr const char* GetDeformModeDisplayName(DeformMode mode) noexcept
		{
			switch (mode)
			{
			case DeformMode::None:        return "None";
			case DeformMode::Wind:        return "Wind / Grass";
			case DeformMode::Wave:        return "Wave / Water";
			case DeformMode::WindAndWave: return "Wind + Wave";
			default:                      return "Unknown";
			}
		}

		struct GlobalWindState
		{
			float directionX = 1.0f;
			float directionZ = 0.0f;
			float strength = 0.0f;
			float speedScale = 1.0f;
			float remainingSeconds = 0.0f;
			float durationSeconds = 0.0f;
		};

		static GlobalWindState& GlobalWind()
		{
			static GlobalWindState state;
			return state;
		}

		static void RequestGlobalWind(float dirX, float dirZ, float strength, float durationSeconds, float speedScale = 1.0f)
		{
			GlobalWindState& state = GlobalWind();
			const float lenSq = dirX * dirX + dirZ * dirZ;
			if (lenSq > 1.0e-8f)
			{
				const float invLen = 1.0f / std::sqrt(lenSq);
				state.directionX = dirX * invLen;
				state.directionZ = dirZ * invLen;
			}
			state.strength = std::clamp(strength, 0.0f, 8.0f);
			state.speedScale = std::clamp(speedScale, 0.0f, 8.0f);
			state.durationSeconds = std::max(0.0f, durationSeconds);
			state.remainingSeconds = state.durationSeconds;
			if (state.durationSeconds <= 0.0f || state.strength <= 0.0f)
			{
				state.strength = 0.0f;
				state.remainingSeconds = 0.0f;
				state.durationSeconds = 0.0f;
				state.speedScale = 1.0f;
			}
		}

		static void StopGlobalWind()
		{
			GlobalWindState& state = GlobalWind();
			state.strength = 0.0f;
			state.remainingSeconds = 0.0f;
			state.durationSeconds = 0.0f;
			state.speedScale = 1.0f;
		}

		static void UpdateGlobalWind(float dt)
		{
			GlobalWindState& state = GlobalWind();
			if (state.remainingSeconds <= 0.0f)
			{
				state.strength = 0.0f;
				state.speedScale = 1.0f;
				return;
			}

			state.remainingSeconds = std::max(0.0f, state.remainingSeconds - std::max(0.0f, dt));
			if (state.remainingSeconds <= 0.0f)
			{
				state.strength = 0.0f;
				state.speedScale = 1.0f;
				state.durationSeconds = 0.0f;
			}
		}

		static float GetGlobalWind01()
		{
			const GlobalWindState& state = GlobalWind();
			if (state.strength <= 0.0f || state.durationSeconds <= 0.0f || state.remainingSeconds <= 0.0f)
			{
				return 0.0f;
			}

			const float t = std::clamp(state.remainingSeconds / std::max(state.durationSeconds, 1.0e-5f), 0.0f, 1.0f);
			const float smooth = t * t * (3.0f - 2.0f * t);
			return state.strength * smooth;
		}

		bool  enableMeshSplit = false;
		int   splitLevel = 8;          // 手動LOD時の分割数。4頂点平面でも波が見えるよう、既定で細かめにする。
		int   splitTargetPart = -1;     // 旧保存データ互換用。-1 = 全パーツ。
		int   deformTargetPart = -1;    // 旧保存データ互換用。-1 = 全パーツ。
		bool  useSplitPartSelection = false;
		bool  useDeformPartSelection = false;
		std::vector<int> splitTargetParts;   // useSplitPartSelection=true のときだけ使用。空なら分割なし。
		std::vector<int> deformTargetParts;  // useDeformPartSelection=true のときだけ使用。空なら変形なし。
		bool  skipSkinnedMeshSplit = true;
		// 分割後のメッシュはCPUで生成するため、通常の静的meshlet生成を避ける。
		// ONの場合でも毎フレーム更新しないので、基本はDEFAULTヒープへ置く。
		bool  useDynamicSplitMesh = true;
		// 元モデルが面ごとに法線を持っている場合、分割後に三角形の角が強く見える。
		// 同じ位置の生成頂点を平均化して、分割境界の見た目をなめらかにする。
		bool  smoothSplitNormals = true;
		float smoothSplitNormalEpsilon = 0.0005f;
		// 1回の分割生成で作る頂点数の上限。大きすぎるモデルは自動でSplit Levelを下げる。
		// エディタ操作中の停止を避けるため、既定は軽めにして必要な場合だけ上げる。
		int   maxSplitGeneratedVertices = 90000;
		// 自動分割再構築は既定OFF。
		// Draw/Inspector表示/実行開始時にGPUリソース生成を走らせると、巨大モデルやSplit=64で固まりやすい。
		// 必要なときだけInspectorの Rebuild Split Mesh Now を押して作る。
		bool  autoBuildSplitMesh = false;
		// 互換用。trueでも autoBuildSplitMesh=false の間は自動生成しない。
		bool  runtimeBuildSplitInUpdate = false;
		bool  runtimeLockSplitAfterFirstBuild = true;

		bool  enableDistanceLod = true;
		float lodCloseDistance = 14.0f;
		float lodNearDistance = 42.0f;
		float lodHysteresis = 3.0f;
		int   lodCloseSplitLevel = 8;
		int   lodNearSplitLevel = 4;
		int   lodFarSplitLevel = 1;
		bool  lodCloseEnableDeform = true;
		bool  lodNearEnableDeform = true;
		bool  lodFarEnableDeform = false;

		bool  enableShaderDeform = false;
		int   deformMode = static_cast<int>(DeformMode::None);
		// 分割生成を止めても、風/波の見た目はシェーダーだけで動かせる。
		// 実行時にLOD/Far設定やEntity停止で見た目まで止まりすぎるのを避ける安全設定。
		bool  runtimeForceShaderDeform = true;
		bool  runtimeAdvanceWhenEntityUpdateStopped = true;
		float runtimeDeformTimeScale = 1.0f;
		int   runtimeForceLodForDeform = 0; // 0=Auto, 1=Close, 2=Near, 3=Far
		// 実行中の固まり対策。頂点変形メッシュは、向きやタイミングによって
		// Velocity / DXR / 重い反射系に入るとGPU完了待ちが起きやすいので既定で安全側に倒す。
		bool  runtimeGpuSafeMode = true;
		bool  runtimeSkipVelocityPass = true;
		bool  runtimeSuppressDxrRegistration = true;
		float runtimeSafeMaxWindAmplitude = 1.25f;
		float runtimeSafeMaxWaveAmplitude = 2.50f;
		float runtimeSafeMaxFrequency = 32.0f;
		int   runtimeSafeMaxSplitLevel = 16; // 実行中は巨大分割LODを描画しない。0以下で無制限。
		float amplitude = 0.045f;
		float frequency = 2.20f;
		float speed = 1.55f;
		float directionX = 1.0f;
		float directionZ = 0.0f;
		float phaseOffset = 0.0f;
		float windHeightMask = 1.0f;
		int   windMaskAxis = 0;       // 0=Auto, 1=X, 2=Y, 3=Z。Blender由来の植物はZが合うことが多い。
		int   windAnchorMode = 0;     // 0=Auto, 1=Min側固定, 2=Max側固定。
		float windMaskPower = 1.35f;  // 大きいほど根元が動きにくい。
		float windHeightRangeScale = 1.0f; // 風マスクの高さ範囲倍率。小さいほど根元側だけ、大きいほど全体が動く。
		// 木の葉向け。高さマスクだけだと選択した葉パーツの根元側が完全停止しやすい。
		// baseInfluenceで根元側の葉にも最低限の揺れを残し、rootPinRatioで本当に固定したい根元だけ止める。
		float windBaseInfluence = 0.18f;
		float windRootPinRatio = 0.02f;
		float windVectorBlend = 0.35f;
		bool  reactToGlobalWind = true;    // NodeGraph/プログラム風で、風・波の強さ/方向/速度を共通変化させる。
		float globalWindResponse = 1.0f;
		// 波の法線反映量。高すぎると反射が白飛びしやすいので、既定は控えめにする。
		float waveNormalStrength = 0.10f;

		// 水面用の見た目補正。
		// 既定はOFFにして、メッシュ分割/揺れだけで元モデルの色・metallic・roughnessを変えない。
		// 水面として使う場合だけプリセットまたはチェックボックスでONにする。
		bool  enableWaterMaterial = false;
		bool  useAlphaBlendTransparency = false;
		float waterOpacity = 0.66f;
		float waterTransmission = 0.52f;
		float waterTintStrength = 0.56f;

		// 水面の太陽反射用。ワールド座標ベースなので、モデルを拡大しても反射の粒が一緒に大きくならない。
		bool  enableWaterSparkle = true;
		float waterSparkleIntensity = 1.35f;
		float waterSparkleWorldScale = 24.0f;
		float waterSparkleSharpness = 48.0f;
		float waterReflectionRoughness = 0.075f;

		float deformTime = 0.0f;
		float prevDeformTime = 0.0f;

		// エディタ/デバッグ表示中だけ、ゲーム実行に入らなくても風・波の動きを確認するためのプレビュー。
		// 再生中かどうかはシーン保存しない。調整値だけを安全な既定値として持つ。
		bool  debugPreviewPlaying = false;
		bool  debugPreviewAutoEnableOnPlay = true;
		bool  debugPreviewForceCloseLod = true;
		int   debugPreviewForcedLod = 0;     // 0=Close, 1=Near, 2=Far
		float debugPreviewSpeed = 1.0f;
		float debugPreviewStepSeconds = 1.0f / 60.0f;

		bool  m_debugPreviewActiveForDraw = false;
		float m_debugPreviewLastDt = 0.0f;

		bool  m_splitDirty = true;
		bool  m_editorLastSplitFailed = false;
		bool  m_editorSplitWasClamped = false;
		int   m_builtSplitLevel = -1;
		int   m_builtTargetPart = std::numeric_limits<int>::min();
		std::string m_builtSplitTargetSignature;
		std::string m_builtPath;
		// path が空の直接ModelData/ModelWorkでも、再構築のたびに分割済みモデルをさらに分割しないための元データキャッシュ。
		std::shared_ptr<ModelData> m_unsplitSourceModel;
		std::string m_unsplitSourcePath;
		int   m_runtimeDistanceLod = 0;
		int   m_runtimeSplitLevel = -1;
		float m_runtimeCameraDistance = 0.0f;
		std::size_t m_lastSourceVertexCount = 0;
		std::size_t m_lastBuiltVertexCount = 0;
		std::size_t m_lastBuiltIndexCount = 0;
		bool  m_usingSplitModel = false;

		void UpdateDeform(float dt)
		{
			m_debugPreviewActiveForDraw = false;
			const float scale = std::clamp(runtimeDeformTimeScale, 0.0f, 16.0f);
			AdvanceDeformTime(dt * scale);
		}

		bool ShouldAdvanceRuntimeDeformWhenStopped() const
		{
			return runtimeAdvanceWhenEntityUpdateStopped &&
				enableShaderDeform &&
				deformMode != static_cast<int>(DeformMode::None);
		}

		void UpdateEditorDebugPreview(float dt)
		{
			m_debugPreviewLastDt = (std::max)(0.0f, dt);

			if (!debugPreviewPlaying)
			{
				m_debugPreviewActiveForDraw = false;
				// 停止中にVelocity系パスが走っても不要な残像を出さない。
				prevDeformTime = deformTime;
				return;
			}

			m_debugPreviewActiveForDraw = true;
			const float safeSpeed = std::clamp(debugPreviewSpeed, 0.0f, 16.0f);
			AdvanceDeformTime(m_debugPreviewLastDt * safeSpeed);
		}

		void StepEditorDebugPreview()
		{
			m_debugPreviewActiveForDraw = true;
			const float safeStep = std::clamp(debugPreviewStepSeconds, 0.0f, 1.0f);
			const float safeSpeed = std::clamp(debugPreviewSpeed, 0.0f, 16.0f);
			AdvanceDeformTime(safeStep * safeSpeed);
		}

		void ResetDeformDebugPreview()
		{
			deformTime = 0.0f;
			prevDeformTime = 0.0f;
			m_debugPreviewLastDt = 0.0f;
		}

		void StartDeformDebugPreview()
		{
			if (debugPreviewAutoEnableOnPlay)
			{
				enableShaderDeform = true;
				if (deformMode == static_cast<int>(DeformMode::None))
				{
					deformMode = static_cast<int>(DeformMode::Wind);
				}
			}
			debugPreviewPlaying = true;
			m_debugPreviewActiveForDraw = true;
		}

		void PauseDeformDebugPreview()
		{
			debugPreviewPlaying = false;
			prevDeformTime = deformTime;
		}

		void AdvanceDeformTime(float dt)
		{
			prevDeformTime = deformTime;
			if (enableShaderDeform && deformMode != static_cast<int>(DeformMode::None))
			{
				deformTime += (std::max)(0.0f, dt);
				if (deformTime > 100000.0f)
				{
					deformTime = std::fmod(deformTime, 1000.0f);
					prevDeformTime = deformTime;
				}
			}
		}

		int GetRuntimeSafeMaxSplitLevel() const
		{
			if (!runtimeGpuSafeMode || runtimeSafeMaxSplitLevel <= 0)
			{
				return 64;
			}
			return std::clamp(runtimeSafeMaxSplitLevel, 1, 64);
		}

		int ApplyRuntimeSafeSplitCap(int level) const
		{
			return std::clamp(level, 1, GetRuntimeSafeMaxSplitLevel());
		}

		void PrepareDistanceLodForDraw(float cameraDistance)
		{
			m_runtimeCameraDistance = (std::max)(0.0f, cameraDistance);
			if (!enableDistanceLod)
			{
				m_runtimeDistanceLod = 0;
				m_runtimeSplitLevel = ApplyRuntimeSafeSplitCap(splitLevel);
				return;
			}

			const float closeDist = (std::max)(0.0f, (std::min)(lodCloseDistance, lodNearDistance));
			const float nearDist = (std::max)(closeDist + 0.01f, (std::max)(lodCloseDistance, lodNearDistance));
			const float h = (std::max)(0.0f, lodHysteresis);
			int next = m_runtimeDistanceLod;
			switch (m_runtimeDistanceLod)
			{
			case 0:
				if (m_runtimeCameraDistance > closeDist + h) next = 1;
				break;
			case 1:
				if (m_runtimeCameraDistance < closeDist - h) next = 0;
				else if (m_runtimeCameraDistance > nearDist + h) next = 2;
				break;
			default:
				if (m_runtimeCameraDistance < nearDist - h) next = 1;
				break;
			}
			m_runtimeDistanceLod = std::clamp(next, 0, 2);
			if (m_debugPreviewActiveForDraw && debugPreviewForceCloseLod)
			{
				// エディタプレビュー中は、カメラが遠いせいでFar LODになり「再生しても動かない」状態を避ける。
				m_runtimeDistanceLod = std::clamp(debugPreviewForcedLod, 0, 2);
			}
			else if (runtimeForceShaderDeform && runtimeForceLodForDeform > 0 &&
				enableShaderDeform && deformMode != static_cast<int>(DeformMode::None))
			{
				// 分割LODは遠距離軽量化に使うが、実行時の風/波までFarで止まると
				// 「実行モードだけ動かない」に見えるため、必要ならシェーダー変形用LODだけ固定する。
				m_runtimeDistanceLod = std::clamp(runtimeForceLodForDeform - 1, 0, 2);
			}
			m_runtimeSplitLevel = GetEffectiveSplitLevel();
		}

		int GetEffectiveSplitLevel() const
		{
			if (!enableDistanceLod)
			{
				return ApplyRuntimeSafeSplitCap(splitLevel);
			}

			switch (std::clamp(m_runtimeDistanceLod, 0, 2))
			{
			case 0: return ApplyRuntimeSafeSplitCap(lodCloseSplitLevel);
			case 1: return ApplyRuntimeSafeSplitCap(lodNearSplitLevel);
			default: return ApplyRuntimeSafeSplitCap(lodFarSplitLevel);
			}
		}

		bool IsShaderDeformActiveForCurrentLod() const
		{
			if (!enableShaderDeform || deformMode == static_cast<int>(DeformMode::None))
			{
				return false;
			}

			if (runtimeForceShaderDeform)
			{
				// 分割生成をOFFにした安全運用でも、見た目の風/波は常にシェーダーで動かす。
				// 距離LODのFarだけで完全停止すると、実行中に止まって見えるため。
				return true;
			}

			if (!enableDistanceLod)
			{
				return true;
			}

			bool lodEnabled = false;
			switch (std::clamp(m_runtimeDistanceLod, 0, 2))
			{
			case 0: lodEnabled = lodCloseEnableDeform; break;
			case 1: lodEnabled = lodNearEnableDeform; break;
			default: lodEnabled = lodFarEnableDeform; break;
			}
			return lodEnabled;
		}

		uint64_t GetDeformTargetPartMaskForShader() const
		{
			if (!useDeformPartSelection)
			{
				return (std::numeric_limits<uint64_t>::max)();
			}

			uint64_t mask = 0;
			for (int partIndex : deformTargetParts)
			{
				if (partIndex >= 0 && partIndex < 64)
				{
					mask |= (uint64_t(1) << static_cast<uint32_t>(partIndex));
				}
			}
			return mask;
		}

		float GetEffectiveGlobalWindStrength() const
		{
			if (!reactToGlobalWind)
			{
				return 0.0f;
			}
			return GetGlobalWind01() * std::clamp(globalWindResponse, 0.0f, 4.0f);
		}

		DirectX::XMFLOAT2 GetEffectiveWindDirection() const
		{
			float localX = directionX;
			float localZ = directionZ;
			float lenSq = localX * localX + localZ * localZ;
			if (lenSq <= 1.0e-8f)
			{
				localX = 1.0f;
				localZ = 0.0f;
				lenSq = 1.0f;
			}
			const float invLocalLen = 1.0f / std::sqrt(lenSq);
			localX *= invLocalLen;
			localZ *= invLocalLen;

			const float global = std::clamp(GetEffectiveGlobalWindStrength() * 0.45f, 0.0f, 1.0f);
			if (global <= 0.0f)
			{
				return DirectX::XMFLOAT2(localX, localZ);
			}

			const GlobalWindState& state = GlobalWind();
			float mixedX = localX * (1.0f - global) + state.directionX * global;
			float mixedZ = localZ * (1.0f - global) + state.directionZ * global;
			const float mixedLenSq = mixedX * mixedX + mixedZ * mixedZ;
			if (mixedLenSq <= 1.0e-8f)
			{
				return DirectX::XMFLOAT2(localX, localZ);
			}
			const float invMixedLen = 1.0f / std::sqrt(mixedLenSq);
			return DirectX::XMFLOAT2(mixedX * invMixedLen, mixedZ * invMixedLen);
		}

		DirectX::XMFLOAT4 GetMeshDeform0() const
		{
			const float enabled = IsShaderDeformActiveForCurrentLod() ? 1.0f : 0.0f;
			const int mode = std::clamp(deformMode, 0, 3);
			const float global = GetEffectiveGlobalWindStrength();
			const float amplitudeScale = (mode == static_cast<int>(DeformMode::Wave))
				? (1.0f + global * 0.55f)
				: (1.0f + global * 0.85f);
			return DirectX::XMFLOAT4(enabled, static_cast<float>(mode), amplitude * amplitudeScale, frequency);
		}

		DirectX::XMFLOAT4 GetMeshDeform0ForDraw() const
		{
			DirectX::XMFLOAT4 v = GetMeshDeform0();
			if (!runtimeGpuSafeMode || v.x <= 0.5f)
			{
				return v;
			}

			const int mode = std::clamp(static_cast<int>(v.y + 0.5f), 0, 3);
			const float fallbackAmp = (mode == static_cast<int>(DeformMode::Wind)) ? 0.8f : 1.0f;
			const float ampCap = (mode == static_cast<int>(DeformMode::Wind))
				? std::clamp(runtimeSafeMaxWindAmplitude, 0.0f, 8.0f)
				: std::clamp(runtimeSafeMaxWaveAmplitude, 0.0f, 8.0f);
			const float freqCap = std::clamp(runtimeSafeMaxFrequency, 0.0001f, 64.0f);

			if (!std::isfinite(v.z)) v.z = fallbackAmp;
			if (!std::isfinite(v.w)) v.w = 2.0f;
			v.z = std::clamp(v.z, -ampCap, ampCap);
			v.w = std::clamp(std::fabs(v.w), 0.0001f, freqCap);
			return v;
		}

		DirectX::XMFLOAT4 GetMeshDeform1() const
		{
			const float global = GetEffectiveGlobalWindStrength();
			const float speedScale = reactToGlobalWind ? std::max(0.0f, GlobalWind().speedScale) : 1.0f;
			return DirectX::XMFLOAT4(speed * (1.0f + global * 0.35f) * speedScale, deformTime, prevDeformTime, phaseOffset);
		}

		DirectX::XMFLOAT4 GetMeshDeform2() const
		{
			const DirectX::XMFLOAT2 dir = GetEffectiveWindDirection();
			const float global = GetEffectiveGlobalWindStrength();
			return DirectX::XMFLOAT4(dir.x, windHeightMask * (1.0f + global * 0.30f), dir.y, waveNormalStrength);
		}

		DirectX::XMFLOAT4 GetMeshDeform3() const
		{
			float waterMode = enableWaterMaterial ? 1.0f : 0.0f;
			if (enableWaterMaterial && useAlphaBlendTransparency)
			{
				waterMode = 2.0f;
			}
			return DirectX::XMFLOAT4(
				waterMode,
				std::clamp(waterOpacity, 0.05f, 1.0f),
				std::clamp(waterTransmission, 0.0f, 1.0f),
				std::clamp(waterTintStrength, 0.0f, 1.0f));
		}

		DirectX::XMFLOAT4 GetMeshDeform4() const
		{
			return DirectX::XMFLOAT4(
				std::clamp(windBaseInfluence, 0.0f, 1.0f),
				std::clamp(windRootPinRatio, 0.0f, 0.95f),
				std::clamp(windVectorBlend, 0.0f, 1.0f),
				0.0f);
		}

		DirectX::XMFLOAT4 GetMeshDeform5() const
		{
			const bool waveMode = deformMode == static_cast<int>(DeformMode::Wave) ||
				deformMode == static_cast<int>(DeformMode::WindAndWave);
			const float intensity = (enableWaterMaterial && enableWaterSparkle && waveMode)
				? std::clamp(waterSparkleIntensity, 0.0f, 8.0f)
				: 0.0f;
			return DirectX::XMFLOAT4(
				intensity,
				std::clamp(waterSparkleWorldScale, 0.1f, 300.0f),
				std::clamp(waterSparkleSharpness, 4.0f, 512.0f),
				std::clamp(waterReflectionRoughness, 0.005f, 0.25f));
		}

		DirectX::XMFLOAT4 GetMeshDeformWindMask() const
		{
			return DirectX::XMFLOAT4(
				static_cast<float>(std::clamp(windMaskAxis, 0, 3)),
				static_cast<float>(std::clamp(windAnchorMode, 0, 2)),
				std::clamp(windMaskPower, 0.05f, 8.0f),
				std::clamp(windHeightRangeScale, 0.05f, 10.0f));
		}

		bool NeedsSplitMeshUpdateForDraw() const
		{
			// Draw中の分割生成は完全禁止。
			// ここでtrueを返すと、エディタ表示・Shadow/Velocity等の描画パスから
			// モデルロード/分割/GPUリソース作成が発生し、固まりの原因になる。
			// 分割が必要な場合は、Inspectorボタンまたは明示的な自動生成設定からだけ行う。
			return false;
		}

		bool NeedsSplitMeshRebuildNow() const
		{
			if (m_editorLastSplitFailed && !m_splitDirty && m_builtPath == path)
			{
				return false;
			}

			const std::string splitSignature = MakePartSelectionSignature(
				useSplitPartSelection, splitTargetPart, splitTargetParts);

			if (!enableMeshSplit)
			{
				return m_usingSplitModel || !HasModel();
			}

			return
				m_splitDirty ||
				m_builtSplitLevel != GetEffectiveSplitLevel() ||
				m_builtTargetPart != splitTargetPart ||
				m_builtSplitTargetSignature != splitSignature ||
				m_builtPath != path ||
				!HasModel();
		}

		bool EnsureSplitMeshCurrent()
		{
			splitLevel = std::clamp(splitLevel, 1, 64);
			lodCloseSplitLevel = std::clamp(lodCloseSplitLevel, 1, 64);
			lodNearSplitLevel = std::clamp(lodNearSplitLevel, 1, 64);
			lodFarSplitLevel = std::clamp(lodFarSplitLevel, 1, 64);
			maxSplitGeneratedVertices = std::clamp(maxSplitGeneratedVertices, 3000, 300000);

			if (!NeedsSplitMeshRebuildNow())
			{
				return !m_editorLastSplitFailed;
			}

			return RebuildSplitModel();
		}

		// 実行中用。Drawパス内でGPUリソースを作り直すと固まりやすいため、
		// Update側で一度だけ安全に作る。距離LODでSplit Levelが変わっても、
		// 実行中は既に作った分割メッシュを使い続ける。
		bool EnsureSplitMeshCurrentForRuntime()
		{
			if (runtimeGpuSafeMode && m_usingSplitModel && m_builtSplitLevel > GetRuntimeSafeMaxSplitLevel())
			{
				if (!autoBuildSplitMesh || !runtimeBuildSplitInUpdate)
				{
					// 既に高分割メッシュを持った状態で実行に入った場合、そのまま描くと
					// 見る向きによってGPUが詰まりやすい。自動再構築が無効なら元メッシュへ戻す。
					return RestoreUnsplitModel();
				}
				m_splitDirty = true;
			}

			if (!autoBuildSplitMesh || !runtimeBuildSplitInUpdate)
			{
				return true;
			}

			splitLevel = std::clamp(splitLevel, 1, 64);
			lodCloseSplitLevel = std::clamp(lodCloseSplitLevel, 1, 64);
			lodNearSplitLevel = std::clamp(lodNearSplitLevel, 1, 64);
			lodFarSplitLevel = std::clamp(lodFarSplitLevel, 1, 64);
			maxSplitGeneratedVertices = std::clamp(maxSplitGeneratedVertices, 3000, 300000);

			if (!enableMeshSplit)
			{
				if (m_usingSplitModel || !HasModel())
				{
					return RestoreUnsplitModel();
				}
				return true;
			}

			if (m_editorLastSplitFailed && !m_splitDirty && m_builtPath == path)
			{
				return false;
			}

			const std::string splitSignature = MakePartSelectionSignature(
				useSplitPartSelection, splitTargetPart, splitTargetParts);
			const bool sameSource = (m_builtPath == path) &&
				(m_builtTargetPart == splitTargetPart) &&
				(m_builtSplitTargetSignature == splitSignature);

			if (runtimeLockSplitAfterFirstBuild && sameSource && !m_splitDirty && m_builtSplitLevel > 0)
			{
				// 実行中の距離LODによるSplit Level差し替えは行わない。
				// 頂点数の多いモデルで、カメラ距離が境界を跨ぐたびに再構築して固まるのを防ぐ。
				// 予算やSkinned除外で実際に分割されなかった場合も、毎フレーム再構築しない。
				return true;
			}

			return RebuildSplitModel();
		}

		void SaveData(Json& json) const override;

		void LoadData(const Json& json) override;

		void ExposeToEditor() override;
		// Inspector の各区画。
		void DrawDeformSettings();
		// DrawDeformSettings の中の区画。
		void DrawDebugPreviewSection();
		void DrawTargetPartsSection();
		void DrawDistanceLodSection();
		void DrawMeshSplitSection();
		void DrawDeformMotionSection();
		void DrawNodeWindSection();
		void DrawWindMaskSection();
		void DrawWaterMaterialSection();
		void DrawBaseRendererSection();
		// パート選択の補助。-1 は All Parts。
		static void ClampPartIndex(int& value, size_t partCount);
		bool DrawPartCombo(const ModelData& data, const char* label, int& value);
		void DrawPartSelectionEditor(const ModelData& data, const char* title, const char* help,
			bool& useSelection, int& legacyPart, std::vector<int>& selectedParts, bool rebuildOnChange);
		// プリセット。どれも分割と Shader 変形を有効にし、用途ごとの値を入れる。
		void DrawPresetButtons(size_t partCount);
		void ApplyPresetCommon();
		void SetDeformTargetsToAllParts();
		void ApplyNatureWindPreset();
		// 2パート以上のモデルは1番 (葉) だけを動かす。
		void ApplyLeafWindPreset(size_t partCount);
		void ApplyWaterWavePreset();

		void MarkSplitDirty()
		{
			m_splitDirty = true;
			m_editorSplitWasClamped = false;
		}

		void CopyAsPlainModelRendererTo(cmp_ModelRenderer& dst) const
		{
			static_cast<cmp_ModelRenderer&>(dst) = static_cast<const cmp_ModelRenderer&>(*this);
			// 削除後に通常ModelRendererとして残す場合は、分割済みランタイムメッシュではなく元モデルへ戻す。
			if (m_unsplitSourceModel)
			{
				dst.model = m_unsplitSourceModel;
			}
		}

	private:
		static void SortUniquePartSelection(std::vector<int>& parts, int maxPartCount)
		{
			parts.erase(
				std::remove_if(parts.begin(), parts.end(), [maxPartCount](int v)
				{
					return v < 0 || v >= maxPartCount;
				}),
				parts.end());
			std::sort(parts.begin(), parts.end());
			parts.erase(std::unique(parts.begin(), parts.end()), parts.end());
		}

		static bool PartSelectionContains(const std::vector<int>& parts, int value)
		{
			return std::find(parts.begin(), parts.end(), value) != parts.end();
		}

		static std::string MakePartSelectionSignature(bool useSelection, int legacyPart, const std::vector<int>& parts)
		{
			if (!useSelection)
			{
				return std::string("legacy:") + std::to_string(legacyPart);
			}

			std::vector<int> sorted = parts;
			std::sort(sorted.begin(), sorted.end());
			sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

			std::ostringstream oss;
			oss << "list:";
			for (int v : sorted)
			{
				oss << v << ',';
			}
			return oss.str();
		}

		bool IsSplitPartSelected(int partIndex) const
		{
			if (useSplitPartSelection)
			{
				return PartSelectionContains(splitTargetParts, partIndex);
			}
			return splitTargetPart < 0 || splitTargetPart == partIndex;
		}

		static bool IsFiniteFloat(float v) noexcept
		{
			return std::isfinite(v);
		}

		static float SafeFinite(float v, float fallback) noexcept
		{
			return IsFiniteFloat(v) ? v : fallback;
		}

		static DirectX::XMFLOAT2 SafeFinite2(const DirectX::XMFLOAT2& v, const DirectX::XMFLOAT2& fallback) noexcept
		{
			return DirectX::XMFLOAT2(
				SafeFinite(v.x, fallback.x),
				SafeFinite(v.y, fallback.y));
		}

		static DirectX::XMFLOAT3 SafeFinite3(const DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback) noexcept
		{
			return DirectX::XMFLOAT3(
				SafeFinite(v.x, fallback.x),
				SafeFinite(v.y, fallback.y),
				SafeFinite(v.z, fallback.z));
		}

		static DirectX::XMFLOAT4 SafeFinite4(const DirectX::XMFLOAT4& v, const DirectX::XMFLOAT4& fallback) noexcept
		{
			return DirectX::XMFLOAT4(
				SafeFinite(v.x, fallback.x),
				SafeFinite(v.y, fallback.y),
				SafeFinite(v.z, fallback.z),
				SafeFinite(v.w, fallback.w));
		}

		static DirectX::XMFLOAT3 Normalize3(const DirectX::XMFLOAT3& v, const DirectX::XMFLOAT3& fallback)
		{
			const DirectX::XMFLOAT3 safeFallback = SafeFinite3(fallback, { 0.0f, 1.0f, 0.0f });
			const float lenSq = v.x * v.x + v.y * v.y + v.z * v.z;
			if (!std::isfinite(lenSq) || lenSq <= 1.0e-10f) return safeFallback;
			const float invLen = 1.0f / std::sqrt(lenSq);
			const DirectX::XMFLOAT3 n(v.x * invLen, v.y * invLen, v.z * invLen);
			return SafeFinite3(n, safeFallback);
		}

		static DirectX::XMFLOAT3 Lerp3(const DirectX::XMFLOAT3& a, const DirectX::XMFLOAT3& b, const DirectX::XMFLOAT3& c, float wa, float wb, float wc)
		{
			return DirectX::XMFLOAT3(
				a.x * wa + b.x * wb + c.x * wc,
				a.y * wa + b.y * wb + c.y * wc,
				a.z * wa + b.z * wb + c.z * wc);
		}

		static DirectX::XMFLOAT4 Lerp4(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b, const DirectX::XMFLOAT4& c, float wa, float wb, float wc)
		{
			return DirectX::XMFLOAT4(
				a.x * wa + b.x * wb + c.x * wc,
				a.y * wa + b.y * wb + c.y * wc,
				a.z * wa + b.z * wb + c.z * wc,
				a.w * wa + b.w * wb + c.w * wc);
		}

		static DirectX::XMFLOAT2 Lerp2(const DirectX::XMFLOAT2& a, const DirectX::XMFLOAT2& b, const DirectX::XMFLOAT2& c, float wa, float wb, float wc)
		{
			return DirectX::XMFLOAT2(
				a.x * wa + b.x * wb + c.x * wc,
				a.y * wa + b.y * wb + c.y * wc);
		}

		static SimpleVertex InterpolateVertex(const SimpleVertex& a, const SimpleVertex& b, const SimpleVertex& c, float wa, float wb, float wc)
		{
			SimpleVertex out{};
			out.position = SafeFinite3(Lerp3(a.position, b.position, c.position, wa, wb, wc), SafeFinite3(a.position, { 0.0f, 0.0f, 0.0f }));
			out.normal = Normalize3(Lerp3(a.normal, b.normal, c.normal, wa, wb, wc), SafeFinite3(a.normal, { 0.0f, 1.0f, 0.0f }));
			out.color = SafeFinite4(Lerp4(a.color, b.color, c.color, wa, wb, wc), { 1.0f, 1.0f, 1.0f, 1.0f });
			out.texcoord = SafeFinite2(Lerp2(a.texcoord, b.texcoord, c.texcoord, wa, wb, wc), { 0.0f, 0.0f });
			out.tangent = SafeFinite4(Lerp4(a.tangent, b.tangent, c.tangent, wa, wb, wc), { 1.0f, 0.0f, 0.0f, 1.0f });
			const DirectX::XMFLOAT3 tangent3 = Normalize3({ out.tangent.x, out.tangent.y, out.tangent.z }, { 1.0f, 0.0f, 0.0f });
			out.tangent.x = tangent3.x;
			out.tangent.y = tangent3.y;
			out.tangent.z = tangent3.z;
			out.tangent.w = (out.tangent.w < 0.0f) ? -1.0f : 1.0f;
			out.boneIndex = a.boneIndex;
			out.boneWeight = SafeFinite4(a.boneWeight, { 1.0f, 0.0f, 0.0f, 0.0f });
			return out;
		}

		struct SplitWeldKey
		{
			long long x = 0;
			long long y = 0;
			long long z = 0;

			bool operator==(const SplitWeldKey& other) const noexcept
			{
				return x == other.x && y == other.y && z == other.z;
			}
		};

		struct SplitWeldKeyHash
		{
			std::size_t operator()(const SplitWeldKey& k) const noexcept
			{
				std::size_t h = static_cast<std::size_t>(k.x) * 73856093ull;
				h ^= static_cast<std::size_t>(k.y) * 19349663ull + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
				h ^= static_cast<std::size_t>(k.z) * 83492791ull + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
				return h;
			}
		};

		struct SplitNormalAccum
		{
			DirectX::XMFLOAT3 normal{ 0.0f, 0.0f, 0.0f };
			DirectX::XMFLOAT3 tangent{ 0.0f, 0.0f, 0.0f };
			float tangentSign = 0.0f;
		};

		static SplitWeldKey MakeSplitWeldKey(const DirectX::XMFLOAT3& p, float epsilon)
		{
			const DirectX::XMFLOAT3 safeP = SafeFinite3(p, { 0.0f, 0.0f, 0.0f });
			const float safeEpsilon = std::max(1.0e-6f, std::fabs(SafeFinite(epsilon, 1.0e-4f)));
			const double inv = 1.0 / static_cast<double>(safeEpsilon);
			return SplitWeldKey{
				static_cast<long long>(std::llround(static_cast<double>(safeP.x) * inv)),
				static_cast<long long>(std::llround(static_cast<double>(safeP.y) * inv)),
				static_cast<long long>(std::llround(static_cast<double>(safeP.z) * inv)) };
		}

		static void SmoothGeneratedNormalsAndTangents(std::vector<SimpleVertex>& vertices, float epsilon)
		{
			if (vertices.empty()) return;

			std::unordered_map<SplitWeldKey, SplitNormalAccum, SplitWeldKeyHash> accum;
			accum.reserve(vertices.size());

			for (const auto& v : vertices)
			{
				auto& a = accum[MakeSplitWeldKey(v.position, epsilon)];
				a.normal.x += v.normal.x;
				a.normal.y += v.normal.y;
				a.normal.z += v.normal.z;
				a.tangent.x += v.tangent.x;
				a.tangent.y += v.tangent.y;
				a.tangent.z += v.tangent.z;
				a.tangentSign += (v.tangent.w < 0.0f) ? -1.0f : 1.0f;
			}

			for (auto& v : vertices)
			{
				const auto it = accum.find(MakeSplitWeldKey(v.position, epsilon));
				if (it == accum.end()) continue;

				v.normal = Normalize3(it->second.normal, v.normal);

				const DirectX::XMFLOAT3 smoothedTangent = Normalize3(it->second.tangent, { v.tangent.x, v.tangent.y, v.tangent.z });
				v.tangent.x = smoothedTangent.x;
				v.tangent.y = smoothedTangent.y;
				v.tangent.z = smoothedTangent.z;
				v.tangent.w = (it->second.tangentSign < 0.0f) ? -1.0f : 1.0f;
			}
		}

		static int ClampSplitLevelToBudget(int requestedSplit, std::size_t triCount, std::size_t maxGeneratedVertices)
		{
			int n = std::clamp(requestedSplit, 1, 64);
			if (triCount == 0) return 1;

			const std::size_t vertexBudget = std::clamp<std::size_t>(maxGeneratedVertices, 3000, 300000);
			const std::size_t indexBudget = std::max<std::size_t>(vertexBudget * 3, 9000);

			while (n > 1)
			{
				const std::size_t vertsPerTri = static_cast<std::size_t>((n + 1) * (n + 2) / 2);
				const std::size_t indicesPerTri = static_cast<std::size_t>(n * n * 3);
				if (triCount <= vertexBudget / vertsPerTri &&
					triCount <= indexBudget / indicesPerTri)
				{
					break;
				}
				--n;
			}
			return n;
		}

		static bool SubdivideMesh(
			Mesh& mesh,
			int split,
			bool smoothNormals,
			bool useDynamicMesh,
			float smoothEpsilon,
			std::size_t maxGeneratedVertices,
			std::size_t& outVertexCount,
			std::size_t& outIndexCount,
			int& outActualSplit)
		{
			outVertexCount = 0;
			outIndexCount = 0;
			outActualSplit = 1;

			const auto& srcVertices = mesh.GetCpuVertices();
			const auto& srcIndices = mesh.GetCpuIndices();
			if (srcVertices.empty() || srcIndices.size() < 3 || (srcIndices.size() % 3) != 0)
			{
				return false;
			}

			const std::size_t triCount = srcIndices.size() / 3;
			const int n = ClampSplitLevelToBudget(split, triCount, maxGeneratedVertices);
			outActualSplit = n;
			if (n <= 1)
			{
				outVertexCount = srcVertices.size();
				outIndexCount = srcIndices.size();
				return true;
			}

			const std::size_t vertsPerTri = static_cast<std::size_t>((n + 1) * (n + 2) / 2);
			const std::size_t indicesPerTri = static_cast<std::size_t>(n * n * 3);

			std::vector<SimpleVertex> dstVertices;
			std::vector<std::uint32_t> dstIndices;
			dstVertices.reserve(triCount * vertsPerTri);
			dstIndices.reserve(triCount * indicesPerTri);

			auto gridIndex = [n](int i, int j) -> std::uint32_t
			{
				// i 行目の開始位置。各行は (n + 1 - i) 個。
				return static_cast<std::uint32_t>((i * (2 * (n + 1) - (i - 1))) / 2 + j);
			};

			for (std::size_t t = 0; t < triCount; ++t)
			{
				const std::uint32_t ia = srcIndices[t * 3 + 0];
				const std::uint32_t ib = srcIndices[t * 3 + 1];
				const std::uint32_t ic = srcIndices[t * 3 + 2];
				if (ia >= srcVertices.size() || ib >= srcVertices.size() || ic >= srcVertices.size())
				{
					return false;
				}

				const SimpleVertex& va = srcVertices[ia];
				const SimpleVertex& vb = srcVertices[ib];
				const SimpleVertex& vc = srcVertices[ic];
				const std::uint32_t base = static_cast<std::uint32_t>(dstVertices.size());

				for (int i = 0; i <= n; ++i)
				{
					for (int j = 0; j <= n - i; ++j)
					{
						const int k = n - i - j;
						const float wb = static_cast<float>(i) / static_cast<float>(n);
						const float wc = static_cast<float>(j) / static_cast<float>(n);
						const float wa = static_cast<float>(k) / static_cast<float>(n);
						dstVertices.push_back(InterpolateVertex(va, vb, vc, wa, wb, wc));
					}
				}

				for (int i = 0; i < n; ++i)
				{
					for (int j = 0; j < n - i; ++j)
					{
						const std::uint32_t a = base + gridIndex(i, j);
						const std::uint32_t b = base + gridIndex(i + 1, j);
						const std::uint32_t c = base + gridIndex(i, j + 1);
						dstIndices.push_back(a);
						dstIndices.push_back(b);
						dstIndices.push_back(c);

						if (j < n - i - 1)
						{
							const std::uint32_t d = base + gridIndex(i + 1, j + 1);
							dstIndices.push_back(b);
							dstIndices.push_back(d);
							dstIndices.push_back(c);
						}
					}
				}
			}

			if (smoothNormals)
			{
				SmoothGeneratedNormalsAndTangents(dstVertices, smoothEpsilon);
			}

			Mesh rebuilt;
			bool created = false;
			if (useDynamicMesh)
			{
				// 分割後メッシュは毎フレーム更新しないため、UPLOADヒープのDynamic VB/IBで描画し続けない。
				// DEFAULTヒープへ置き、生成meshletだけを避けることで、特定方向を向いた時のGPU待ち/フリーズを防ぐ。
				created = rebuilt.CreateFromDataNoMeshlets(Dx12Device::Instance().GetDevice(), dstVertices, dstIndices);
				if (!created)
				{
					created = rebuilt.CreateDynamic(Dx12Device::Instance().GetDevice(), dstVertices.size(), dstIndices.size()) &&
						rebuilt.UpdateDynamic(dstVertices, dstIndices);
				}
			}
			if (!created)
			{
				created = rebuilt.CreateFromData(Dx12Device::Instance().GetDevice(), dstVertices, dstIndices);
			}
			if (!created)
			{
				return false;
			}

			mesh = std::move(rebuilt);
			outVertexCount = dstVertices.size();
			outIndexCount = dstIndices.size();
			return true;
		}

		std::shared_ptr<ModelData> ResolveUnsplitSourceModel()
		{
			const std::string currentPath = NormalizeSlashes(path);
			if (!currentPath.empty())
			{
				if (m_unsplitSourceModel && m_unsplitSourcePath == currentPath)
				{
					return m_unsplitSourceModel;
				}

				auto loaded = AssetsDX12::Instance().LoadModel(Win32PathUtils::Utf8ToFsPath(currentPath));
				if (loaded)
				{
					m_unsplitSourceModel = loaded;
					m_unsplitSourcePath = currentPath;
				}
				return loaded;
			}

			if (!m_unsplitSourceModel)
			{
				m_unsplitSourceModel = GetModelDataShared();
				m_unsplitSourcePath.clear();
			}
			return m_unsplitSourceModel;
		}

		bool RestoreUnsplitModel()
		{
			auto source = ResolveUnsplitSourceModel();
			if (source)
			{
				model = source;
				EnsurePartOverrideSize(source->GetMeshParts().size());
				ApplyAllMaterialOverrides();
				m_lastSourceVertexCount = 0;
				m_lastBuiltVertexCount = 0;
				m_lastBuiltIndexCount = 0;
				for (const auto& part : source->GetMeshParts())
				{
					m_lastSourceVertexCount += part.mesh.GetCpuVertices().size();
					m_lastBuiltVertexCount += part.mesh.GetCpuVertices().size();
					m_lastBuiltIndexCount += part.mesh.GetCpuIndices().size();
				}
				m_usingSplitModel = false;
				m_editorLastSplitFailed = false;
				m_builtSplitLevel = 1;
				m_builtTargetPart = splitTargetPart;
				m_builtSplitTargetSignature = MakePartSelectionSignature(
					useSplitPartSelection, splitTargetPart, splitTargetParts);
				m_builtPath = path;
				m_splitDirty = false;
				return true;
			}

			// 失敗した状態でDrawから毎フレーム再試行するとエディタが固まるため、
			// 次に設定やパスが変わるまで再試行しない。
			m_editorLastSplitFailed = true;
			m_builtPath = path;
			m_splitDirty = false;
			return false;
		}

		bool RebuildSplitModel()
		{
			m_editorLastSplitFailed = false;
			m_lastSourceVertexCount = 0;
			m_lastBuiltVertexCount = 0;
			m_lastBuiltIndexCount = 0;

			if (!enableMeshSplit)
			{
				return RestoreUnsplitModel();
			}

			std::shared_ptr<ModelData> source = ResolveUnsplitSourceModel();
			if (!source)
			{
				// Draw中の連続ロード失敗を止める。
				m_editorLastSplitFailed = true;
				m_builtPath = path;
				m_splitDirty = false;
				return false;
			}

			auto cloned = std::make_shared<ModelData>(*source);
			auto& parts = cloned->GetMeshPartsMutable();
			const int partCount = static_cast<int>(parts.size());
			SortUniquePartSelection(splitTargetParts, partCount);
			SortUniquePartSelection(deformTargetParts, partCount);
			const int effectiveSplit = GetEffectiveSplitLevel();
			const std::size_t vertexBudget = static_cast<std::size_t>(std::clamp(maxSplitGeneratedVertices, 3000, 300000));

			bool ok = true;
			bool anySplitApplied = false;
			std::size_t totalGeneratedVertices = 0;
			for (std::size_t i = 0; i < parts.size(); ++i)
			{
				auto& part = parts[i];
				const auto& verts = part.mesh.GetCpuVertices();
				const auto& inds = part.mesh.GetCpuIndices();
				m_lastSourceVertexCount += verts.size();

				const bool targetMatches = IsSplitPartSelected(static_cast<int>(i));
				if (!targetMatches)
				{
					m_lastBuiltVertexCount += verts.size();
					m_lastBuiltIndexCount += inds.size();
					continue;
				}

				if (skipSkinnedMeshSplit && part.skinned)
				{
					m_lastBuiltVertexCount += verts.size();
					m_lastBuiltIndexCount += inds.size();
					continue;
				}

				std::size_t remainingBudget = (totalGeneratedVertices < vertexBudget)
					? (vertexBudget - totalGeneratedVertices)
					: 0;
				if (remainingBudget < 3000)
				{
					// 予算を超えるパーツは元メッシュのまま残す。固まり回避を優先する。
					m_editorSplitWasClamped = true;
					m_lastBuiltVertexCount += verts.size();
					m_lastBuiltIndexCount += inds.size();
					continue;
				}

				std::size_t builtV = 0;
				std::size_t builtI = 0;
				int actualSplit = 1;
				if (SubdivideMesh(
					part.mesh,
					effectiveSplit,
					smoothSplitNormals,
					useDynamicSplitMesh,
					smoothSplitNormalEpsilon,
					remainingBudget,
					builtV,
					builtI,
					actualSplit))
				{
					if (actualSplit != effectiveSplit)
					{
						m_editorSplitWasClamped = true;
					}
					totalGeneratedVertices += builtV;
					m_lastBuiltVertexCount += builtV;
					m_lastBuiltIndexCount += builtI;
					anySplitApplied = anySplitApplied || (actualSplit > 1);
				}
				else
				{
					ok = false;
					m_lastBuiltVertexCount += verts.size();
					m_lastBuiltIndexCount += inds.size();
				}
			}

			auto work = std::make_shared<ModelWork>(cloned);
			model = work;

			EnsurePartOverrideSize(parts.size());
			ApplyAllMaterialOverrides();

			m_builtSplitLevel = effectiveSplit;
			m_builtTargetPart = splitTargetPart;
			m_builtSplitTargetSignature = MakePartSelectionSignature(
				useSplitPartSelection, splitTargetPart, splitTargetParts);
			m_builtPath = path;
			m_splitDirty = false;
			m_editorLastSplitFailed = !ok;
			m_usingSplitModel = anySplitApplied;
			return ok;
		}
	};
}
