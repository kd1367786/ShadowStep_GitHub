#include "Pch.h"
#include "Scr/Common/Render/sys_RenderTransform.h"

// System の具体的な描画・編集の依存はこの実装ファイルだけで解決する。
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/ECS/Systems/Move/ParallelTransformHierarchy.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Common/Render/Terrain/cmp_TerrainRenderer.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"
#include "Scr/Common/Render/cmp_SphereMorphEffect.h"
#include "Scr/Common/Render/cmp_ModelAura.h"
#include "Scr/Common/Render/cmp_ModelDissolve.h"
#include "Scr/Common/Render/cmp_Polygon3DRenderer.h"
#include "Scr/Common/Move/cmp_FaceCamera.h"
#include "Framework/Runtime/EditorBridge.h"
#include "Framework/Graphics/Geometry/ModelRaycast.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "ImGuizmo.h"

namespace ECS
{
	namespace
	{
		namespace RenderTransformConfig
		{
			inline constexpr size_t kInitialTransformEntityReserve = 256;
			inline constexpr int kMaxTransformHierarchyDepth = 64;
			inline constexpr float kMinSafeScaleAbs = 0.0001f;
			inline constexpr float kMaxSafeScaleAbs = 1000.0f;
		}

		inline bool RenderTransform_IsFiniteFloat(float v)
		{
			return std::isfinite(v);
		}

		inline bool RenderTransform_IsFiniteVector(const Math::Vector3& v)
		{
			return RenderTransform_IsFiniteFloat(v.x) && RenderTransform_IsFiniteFloat(v.y) && RenderTransform_IsFiniteFloat(v.z);
		}

		inline bool RenderTransform_IsFiniteXMFLOAT3(const DirectX::XMFLOAT3& v)
		{
			return RenderTransform_IsFiniteFloat(v.x) && RenderTransform_IsFiniteFloat(v.y) && RenderTransform_IsFiniteFloat(v.z);
		}

		inline bool RenderTransform_IsFiniteMatrix(const Math::Matrix& m)
		{
			DirectX::XMFLOAT4X4 stored{};
			DirectX::XMStoreFloat4x4(&stored, static_cast<DirectX::XMMATRIX>(m));
			const float* values = &stored._11;
			for (int i = 0; i < 16; ++i)
			{
				if (!RenderTransform_IsFiniteFloat(values[i])) return false;
			}
			return true;
		}

		inline Math::Vector3 RenderTransform_SafeScale(const Math::Vector3& value)
		{
			auto sanitize = [](float v) -> float
				{
					if (!std::isfinite(v)) return 1.0f;
					if (std::fabs(v) < RenderTransformConfig::kMinSafeScaleAbs) return (v < 0.0f) ? -RenderTransformConfig::kMinSafeScaleAbs : RenderTransformConfig::kMinSafeScaleAbs;
					if (v > RenderTransformConfig::kMaxSafeScaleAbs) return RenderTransformConfig::kMaxSafeScaleAbs;
					if (v < -RenderTransformConfig::kMaxSafeScaleAbs) return -RenderTransformConfig::kMaxSafeScaleAbs;
					return v;
				};
			return Math::Vector3(sanitize(value.x), sanitize(value.y), sanitize(value.z));
		}

		inline Math::Vector3 RenderTransform_ExtractWorldScale(const Math::Matrix& world, const Math::Vector3& fallbackLocalScale)
		{
			const Math::Vector3 row0(world._11, world._12, world._13);
			const Math::Vector3 row1(world._21, world._22, world._23);
			const Math::Vector3 row2(world._31, world._32, world._33);
			Math::Vector3 scale(row0.Length(), row1.Length(), row2.Length());
			if (!RenderTransform_IsFiniteVector(scale))
			{
				scale = fallbackLocalScale;
			}
			return RenderTransform_SafeScale(scale);
		}

		inline Math::Matrix RenderTransform_SafeFallbackWorld(const TransformComponent& tr)
		{
			Math::Vector3 pos = tr.transform.position;
			if (!RenderTransform_IsFiniteVector(pos)) pos = Math::Vector3::Zero;
			return Math::Matrix::CreateTranslation(pos.x, pos.y, pos.z);
		}

		inline bool RenderTransform_MakeSafeWorld(const TransformComponent& tr, Math::Matrix& inOutWorld)
		{
			if (RenderTransform_IsFiniteMatrix(inOutWorld)) return true;
			inOutWorld = RenderTransform_SafeFallbackWorld(tr);
			return RenderTransform_IsFiniteMatrix(inOutWorld);
		}

	} // namespace

	sys_RenderTransform::MotionRenderPolicy sys_RenderTransform::ResolveMotionRenderPolicy(World& world, Entity e)
	{
		MotionRenderPolicy policy{};
		if (const auto* face = world.Get<cmp_FaceCamera>(e))
		{
			if (face->enabled)
			{
				policy.hasVisualMotion = true;
				policy.writeVelocity = policy.writeVelocity && face->writeVelocity;
				policy.castShadow = policy.castShadow && face->castShadow;
				policy.registerDxr = policy.registerDxr && face->registerDxr;
			}
		}

		if (const auto* sphereMorph = world.Get<cmp_SphereMorphEffect>(e))
		{
			if (sphereMorph->enabled && sphereMorph->IsActive())
			{
				policy.hasVisualMotion = true;
				policy.writeVelocity = policy.writeVelocity && sphereMorph->writeVelocity;
				policy.castShadow = policy.castShadow && sphereMorph->castShadow;
				policy.registerDxr = policy.registerDxr && sphereMorph->registerDxr;
			}
		}

		return policy;
	}

	void sys_RenderTransform::ApplyRuntimeVisualPose(const cmp_ModelRenderer& model, DrawMatrices& draw)
	{
		if (!model.m_runtimeVisualPoseActive || !draw.valid) return;
		auto applyAboutOrigin = [](Math::Matrix& world, const Math::Matrix& pose)
		{
			const Math::Vector3 pivot(world._41, world._42, world._43);
			world = world * Math::Matrix::CreateTranslation(-pivot) * pose * Math::Matrix::CreateTranslation(pivot);
		};
		applyAboutOrigin(draw.world, model.m_runtimeVisualPose);
		applyAboutOrigin(draw.prevWorld, model.m_runtimeVisualPrevPose);
	}

	void sys_RenderTransform::ApplyAmbientVisualFloat(World& world, Entity e, const cmp_ModelRenderer& model, DrawMatrices& draw)
	{
		ApplyRuntimeVisualPose(model, draw);
		if (!model.ambientVisualEnabled || !model.ambientFloatEnabled || !draw.valid) return;
		const float hz = std::clamp(model.ambientFloatFrequencyHz, 0.0f, 8.0f);
		if (hz <= 0.0f) return;

		auto resolveOffset = [&](float timeSeconds, float& ox, float& oy, float& oz)
		{
			const float phase = timeSeconds * DirectX::XM_2PI * hz + model.ambientFloatPhaseRadians;
			ox = std::sin(phase * 0.73f + 1.31f) * model.ambientFloatAmplitude.x;
			oy = std::sin(phase) * model.ambientFloatAmplitude.y;
			oz = std::cos(phase * 0.61f + 0.47f) * model.ambientFloatAmplitude.z;
		};

		float ox = 0.0f, oy = 0.0f, oz = 0.0f;
		float pox = 0.0f, poy = 0.0f, poz = 0.0f;
		resolveOffset(model.m_ambientVisualTimeSeconds, ox, oy, oz);
		resolveOffset(model.m_ambientVisualPrevTimeSeconds, pox, poy, poz);
		if (!std::isfinite(ox) || !std::isfinite(oy) || !std::isfinite(oz) ||
			!std::isfinite(pox) || !std::isfinite(poy) || !std::isfinite(poz)) return;

		// The model animator already resolves player grounded/airborne state and stores
		// it as a renderer-side blend. The render system must not depend on game-specific
		// cmp_Player, otherwise component registration/include order can break compilation.
		const float currentBlend = std::clamp(model.m_ambientVisualGroundBlend, 0.0f, 1.0f);
		const float previousBlend = std::clamp(model.m_ambientVisualPrevGroundBlend, 0.0f, 1.0f);
		ox *= currentBlend; oy *= currentBlend; oz *= currentBlend;
		pox *= previousBlend; poy *= previousBlend; poz *= previousBlend;

		draw.world._41 += ox;
		draw.world._42 += oy;
		draw.world._43 += oz;
		draw.prevWorld._41 += pox;
		draw.prevWorld._42 += poy;
		draw.prevWorld._43 += poz;
	}

	template<class ShaderT>
	bool sys_RenderTransform::ApplySphereMorphShaderParams(World& world, Entity e, ShaderT& shader)
	{
		const auto* morph = world.Get<cmp_SphereMorphEffect>(e);
		if (!morph || !morph->enabled || !morph->IsActive()) return false;

		const float amount = std::clamp(std::isfinite(morph->morphAmount) ? morph->morphAmount : 0.0f, 0.0f, 1.0f);
		const float radius = std::max(0.01f, std::isfinite(morph->resolvedSphereRadius) ? std::fabs(morph->resolvedSphereRadius) : 0.65f);
		const DirectX::XMFLOAT3 center = morph->resolvedWorldCenter;
		shader.SetMeshDeformParams(
			DirectX::XMFLOAT4(1.0f, 4.0f, amount, radius),
			DirectX::XMFLOAT4(center.x, center.y, center.z, 0.0f),
			DirectX::XMFLOAT4(1.0f, 1.0f, 0.0f, 0.0f),
			DirectX::XMFLOAT4(0.0f, 1.0f, 0.0f, 0.0f),
			DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f),
			DirectX::XMFLOAT4(0.0f, 0.0f, 0.0f, 0.0f),
			DirectX::XMFLOAT4(0.0f, 0.0f, 1.0f, 1.0f),
			-1,
			(std::numeric_limits<uint64_t>::max)());
		return true;
	}

	void sys_RenderTransform::RefreshTransformWorldForDraw(World& world)
	{
		// ImGui / hot-reloadコードは TransformComponent の値を直接編集できるため、
		// Draw()前に現在worldキャッシュを必ず作り直す。
		//
		// 親子表は Entity.index を添字にした平坦な配列（ParallelTransformHierarchy）で持ち、
		// 確保もハッシュ計算もなくしてある。さらに部分木ごとにジョブスレッドで並列計算する。
		// バッファは呼び出し間で使い回す。描画スレッドからのみ呼ばれる前提。
		static ParallelTransformHierarchy s_hierarchy;

		// 逐次: 直接編集で壊れた値が入っても、描画側へNaN/Infや極端なScaleを流さない。
		s_hierarchy.Build(world, [](Entity, TransformComponent& tr)
			{
				if (!RenderTransform_IsFiniteVector(tr.transform.position)) tr.transform.position = Math::Vector3::Zero;
				if (!RenderTransform_IsFiniteVector(tr.transform.rotation)) tr.transform.rotation = Math::Vector3::Zero;
				tr.transform.scale = RenderTransform_SafeScale(tr.transform.scale);
			});

		// 並列: 各ノードは自分の TransformComponent だけを書き換える。
		s_hierarchy.Traverse([](TransformComponent& tr, const Math::Matrix& parentWorld)
			{
				Math::Matrix safeParent = parentWorld;
				if (!RenderTransform_IsFiniteMatrix(safeParent)) safeParent = Math::Matrix::Identity;

				Math::Matrix local = tr.transform.GetLocalMatrixSM();
				if (!RenderTransform_IsFiniteMatrix(local))
				{
					tr.transform.position = Math::Vector3::Zero;
					tr.transform.rotation = Math::Vector3::Zero;
					tr.transform.scale = Math::Vector3(1.0f, 1.0f, 1.0f);
					tr.transform.matrixMode = false;
					tr.transform.MarkDirty();
					local = tr.transform.GetLocalMatrixSM();
				}

				tr.world = local * safeParent;
				if (!RenderTransform_IsFiniteMatrix(tr.world))
				{
					tr.world = RenderTransform_SafeFallbackWorld(tr);
				}
				tr.dirty = false;
				if (!tr.hasPrevWorld || !RenderTransform_IsFiniteMatrix(tr.prevWorld))
				{
					tr.prevWorld = tr.world;
					tr.hasPrevWorld = true;
				}
			}, RenderTransformConfig::kMaxTransformHierarchyDepth);

		// 親子循環や壊れた親参照でrootsから到達できないTransformを残すと、
		// 描画側が古いworldを参照して固まる原因になるため安全なローカルworldで復旧する。
		s_hierarchy.ForEachUnreached([](Entity, TransformComponent& tr)
			{
				tr.hasParent = false;
				tr.parent = {};
				tr.world = tr.transform.GetLocalMatrixSM();
				if (!RenderTransform_IsFiniteMatrix(tr.world)) tr.world = RenderTransform_SafeFallbackWorld(tr);
				tr.prevWorld = tr.world;
				tr.hasPrevWorld = true;
				tr.dirty = false;
			});
	}

	bool sys_RenderTransform::BuildFaceCameraWorldForDraw(World& world, Entity e, const TransformComponent& tr, const Math::Matrix& baseWorld, Math::Matrix& outWorld)
	{
		const auto* face = world.Get<cmp_FaceCamera>(e);
		if (!face || !face->enabled) return false;

		if (!RenderTransform_IsFiniteMatrix(baseWorld)) return false;

		DirectX::XMFLOAT3 cameraPosFloat{};
		if (!ShaderManager::Instance().Standard().TryGetSceneCameraPosition(cameraPosFloat)) return false;
		if (!RenderTransform_IsFiniteXMFLOAT3(cameraPosFloat)) return false;

		const Math::Vector3 cameraPos(cameraPosFloat.x, cameraPosFloat.y, cameraPosFloat.z);
		const Math::Vector3 worldPos(baseWorld._41, baseWorld._42, baseWorld._43);
		if (!RenderTransform_IsFiniteVector(cameraPos) || !RenderTransform_IsFiniteVector(worldPos)) return false;

		Math::Vector3 toCamera = cameraPos - worldPos;
		if (!RenderTransform_IsFiniteVector(toCamera)) return false;
		if (face->yawOnly) toCamera.y = 0.0f;

		float minDistance = face->minDistance;
		if (!std::isfinite(minDistance)) minDistance = 0.0001f;
		minDistance = std::max(minDistance, 0.0001f);
		const float lengthSquared = toCamera.LengthSquared();
		if (!std::isfinite(lengthSquared) || lengthSquared < minDistance * minDistance) return false;

		toCamera.Normalize();
		if (!RenderTransform_IsFiniteVector(toCamera)) return false;

		const float horizontalLen = std::sqrt(toCamera.x * toCamera.x + toCamera.z * toCamera.z);
		float pitch = face->yawOnly ? 0.0f : -std::atan2(toCamera.y, std::max(horizontalLen, 1.0e-6f));
		float yaw = std::atan2(toCamera.x, toCamera.z);
		float roll = 0.0f;

		auto safeDeg = [](float v) -> float
			{
				if (!std::isfinite(v)) return 0.0f;
				return std::clamp(v, -360.0f, 360.0f);
			};

		yaw += cmp_FaceCamera::AxisYawOffsetRadians(face->forwardAxis);
		pitch += DirectX::XMConvertToRadians(safeDeg(face->rotationOffsetDegrees.x));
		yaw += DirectX::XMConvertToRadians(safeDeg(face->rotationOffsetDegrees.y));
		roll += DirectX::XMConvertToRadians(safeDeg(face->rotationOffsetDegrees.z));

		if (!std::isfinite(pitch) || !std::isfinite(yaw) || !std::isfinite(roll)) return false;

		const Math::Vector3 scale = RenderTransform_ExtractWorldScale(baseWorld, tr.transform.scale);
		outWorld =
			Math::Matrix::CreateScale(scale.x, scale.y, scale.z) *
			Math::Matrix::CreateFromYawPitchRoll(yaw, pitch, roll) *
			Math::Matrix::CreateTranslation(worldPos.x, worldPos.y, worldPos.z);
		return RenderTransform_IsFiniteMatrix(outWorld);
	}

	bool sys_RenderTransform::HasRootTransformVelocity(const TransformComponent& tr) noexcept
	{
		if (!tr.hasPrevWorld) return false;
		return std::memcmp(&tr.world, &tr.prevWorld, sizeof(Math::Matrix)) != 0;
	}

	sys_RenderTransform::DrawMatrices sys_RenderTransform::BuildDrawMatrices(World& world, Entity e, const TransformComponent& tr)
	{
		DrawMatrices result{};
		result.world = tr.world;
		if (!RenderTransform_MakeSafeWorld(tr, result.world)) return result;

		result.prevWorld = (tr.hasPrevWorld && RenderTransform_IsFiniteMatrix(tr.prevWorld)) ? tr.prevWorld : result.world;

		auto& shader = ShaderManager::Instance().Standard();
		if (!shader.IsShadowPass() && !shader.IsVelocityPass())
		{
			Math::Matrix faceWorld = result.world;
			if (BuildFaceCameraWorldForDraw(world, e, tr, result.world, faceWorld))
			{
				// FaceCameraは描画用の一時行列だけで向きを変える。
				// Transformへ書き戻さないことで、描画中の再計算・親子更新・Velocity更新の揺れを防ぐ。
				result.world = faceWorld;
				result.prevWorld = faceWorld;
			}
		}

		result.valid = RenderTransform_IsFiniteMatrix(result.world) && RenderTransform_IsFiniteMatrix(result.prevWorld);
		return result;
	}

	// モデルのローカルAABBからディゾルブの範囲を求める。
	// System の外部へ公開する必要がない補助処理のため、この cpp 内に限定する。
	// シェーダーは上下の順番をワールドの高さで決めるので、ローカルの箱を今の world で変換し、ワールドYの範囲にする。
	// こうすると、スキンメッシュやノードごとに座標系が違う部品でも、体の下端→上端が1本の線でつながる。
	static bool DissolveWorldYRange(const DirectX::XMFLOAT3& localCenter, const DirectX::XMFLOAT3& localExtents,
		DirectX::FXMMATRIX world, float& outMin, float& outMax)
	{
		float lo = std::numeric_limits<float>::max();
		float hi = -std::numeric_limits<float>::max();
		for (int i = 0; i < 8; ++i)
		{
			const DirectX::XMVECTOR corner = DirectX::XMVectorSet(
				localCenter.x + ((i & 1) ? localExtents.x : -localExtents.x),
				localCenter.y + ((i & 2) ? localExtents.y : -localExtents.y),
				localCenter.z + ((i & 4) ? localExtents.z : -localExtents.z), 1.0f);
			const float y = DirectX::XMVectorGetY(DirectX::XMVector3TransformCoord(corner, world));
			if (!std::isfinite(y)) return false;
			lo = std::min(lo, y);
			hi = std::max(hi, y);
		}
		if (!(hi - lo > 1.0e-4f)) return false;
		// スキンメッシュはポーズで既定の箱から少しはみ出すので、上下に少し余裕を持たせる。
		// 余裕が無いと、はみ出た所が最初から見えていたり、最後まで残ったりする。
		const float margin = (hi - lo) * 0.06f;
		outMin = lo - margin;
		outMax = hi + margin;
		return true;
	}

	template<class Renderer>
	static StandardShader::DissolveParams BuildDissolveParams(const cmp_ModelDissolve& dissolve, const Renderer& mr, float amount,
		DirectX::FXMMATRIX world)
	{
		const cmp_ModelDissolve::Look& look = dissolve.ResolvedLook();

		// ローカルの範囲（ノイズの細かさの基準にもする）。手動の時は X/Z を 0 とした縦の線として扱う。
		DirectX::XMFLOAT3 localCenter{ 0.0f, (dissolve.sweepLocalMin + dissolve.sweepLocalMax) * 0.5f, 0.0f };
		DirectX::XMFLOAT3 localExtents{ 0.0f, std::fabs(dissolve.sweepLocalMax - dissolve.sweepLocalMin) * 0.5f, 0.0f };
		if constexpr (std::is_same_v<std::remove_cv_t<std::remove_reference_t<Renderer>>, cmp_ModelRenderer>)
		{
			if (dissolve.useModelBounds)
			{
				auto data = mr.GetModelDataShared();
				if (data && data->HasBounds())
				{
					const DirectX::XMFLOAT3& center = data->GetBoundsCenter();
					const DirectX::XMFLOAT3& extents = data->GetBoundsExtents();
					if (std::isfinite(center.x) && std::isfinite(center.y) && std::isfinite(center.z) &&
						std::isfinite(extents.x) && std::isfinite(extents.y) && std::isfinite(extents.z) && extents.y > 1.0e-4f)
					{
						localCenter = center;
						localExtents = extents;
					}
				}
			}
		}
		const float height = std::max(localExtents.y * 2.0f, 1.0e-3f);

		float sweepMin = 0.0f;
		float sweepMax = 0.0f;
		if (!DissolveWorldYRange(localCenter, localExtents, world, sweepMin, sweepMax))
		{
			// 変換できない（拡縮 0 など）時は、本体の位置からローカルの高さぶんを取る。
			const float originY = DirectX::XMVectorGetY(world.r[3]);
			sweepMin = originY + localCenter.y - localExtents.y;
			sweepMax = originY + localCenter.y + localExtents.y;
		}

		StandardShader::DissolveParams params{};
		params.amount = amount;
		params.edgeWidth = look.edgeWidth;
		params.sweepWeight = look.sweepWeight;
		switch (static_cast<cmp_ModelDissolve::Sweep>(look.sweep))
		{
		case cmp_ModelDissolve::Sweep::BottomFirst: params.sweepDirection = 1.0f; break;
		case cmp_ModelDissolve::Sweep::TopFirst: params.sweepDirection = -1.0f; break;
		case cmp_ModelDissolve::Sweep::Fade: params.sweepDirection = 2.0f; break;
		default: params.sweepDirection = 0.0f; break;
		}
		params.edgeColor = look.edgeColor;
		params.edgeIntensity = look.edgeIntensity;
		params.charStrength = look.charStrength;
		params.sweepLocalMin = sweepMin;
		params.sweepLocalMax = sweepMax;
		params.noiseScale = look.noiseDensity / height;
		params.timeSeconds = dissolve.m_timeSeconds;
		return params;
	}

	float sys_RenderTransform::ResolveDissolveAmount(World& world, Entity e)
	{
		const cmp_ModelDissolve* dissolve = world.Get<cmp_ModelDissolve>(e);
		return dissolve ? dissolve->ResolvedAmount() : 0.0f;
	}

	template<class Renderer>
	void sys_RenderTransform::DrawRenderer(World& world, Entity e, Renderer& mr, TransformComponent& tr, DrawPhase3D pass)
	{
		if (!mr.enabled) return;
		if (!mr.HasModel()) return;
		if ((mr.drawPhase & pass) == None) return;

		const cmp_ModelDissolve* dissolve = world.Get<cmp_ModelDissolve>(e);
		const float dissolveAmount = dissolve ? dissolve->ResolvedAmount() : 0.0f;
		if (dissolveAmount >= kDissolveFullyHiddenAmount) return;
		const bool dissolveActive = dissolveAmount > kDissolveMinVisibleAmount;

		auto& shader = ShaderManager::Instance().Standard();
		const MotionRenderPolicy policy = ResolveMotionRenderPolicy(world, e);
		if (policy.hasVisualMotion)
		{
			if (shader.IsShadowPass() && !policy.castShadow) return;
			if (shader.IsVelocityPass() && !policy.writeVelocity) return;
		}

		if constexpr (std::is_same_v<std::remove_cv_t<std::remove_reference_t<Renderer>>, cmp_ModelRenderer>)
		{
			const bool hasAmbientRootVelocity = mr.ambientVisualEnabled && mr.ambientFloatEnabled &&
				std::clamp(mr.ambientFloatFrequencyHz, 0.0f, 8.0f) > 0.0f &&
				(std::fabs(mr.ambientFloatAmplitude.x) > 1.0e-6f || std::fabs(mr.ambientFloatAmplitude.y) > 1.0e-6f || std::fabs(mr.ambientFloatAmplitude.z) > 1.0e-6f);
			if (shader.IsVelocityPass() && !HasRootTransformVelocity(tr) && !hasAmbientRootVelocity)
			{
				// Static ModelData cannot produce object velocity without a root transform delta.
				// Reject it before camera distance / LOD / material traversal instead of letting
				// StandardShader discover the same condition once per mesh part. ModelWork is
				// intentionally kept because node animation may move non-skinned mesh parts.
				if (!mr.GetModelWorkShared())
				{
					auto data = mr.GetModelDataShared();
					if (data && !data->HasSkinnedMesh()) return;
				}
			}
		}

		DrawMatrices draw = BuildDrawMatrices(world, e, tr);
		if (!draw.valid) return;
		if constexpr (std::is_same_v<std::remove_cv_t<std::remove_reference_t<Renderer>>, cmp_ModelRenderer>)
		{
			ApplyAmbientVisualFloat(world, e, mr, draw);
		}
		if (policy.hasVisualMotion && !policy.writeVelocity)
		{
			// 拡縮演出を見た目専用にする。prevWorld差分でVelocity候補化させない。
			draw.prevWorld = draw.world;
		}


		float cameraDistance = 0.0f;
		DirectX::XMFLOAT3 cameraPos{};
		if (shader.TryGetSceneCameraPosition(cameraPos) && RenderTransform_IsFiniteXMFLOAT3(cameraPos))
		{
			const float dx = draw.world._41 - cameraPos.x;
			const float dy = draw.world._42 - cameraPos.y;
			const float dz = draw.world._43 - cameraPos.z;
			const float distSq = dx * dx + dy * dy + dz * dz;
			cameraDistance = std::isfinite(distSq) ? std::sqrt(std::max(distSq, 0.0f)) : 0.0f;
		}

		const bool shadowPass = shader.IsShadowPass();
		const auto& selectedModel = mr.SelectModelForDraw(cameraDistance, shadowPass, shader);
		const bool visualPass = !shadowPass && !shader.IsVelocityPass();
		const DirectX::XMFLOAT4 drawColor = mr.GetCurrentLodDrawColor(mr.color, visualPass);
		const bool suppressVelocity = policy.hasVisualMotion && !policy.writeVelocity;
		const bool suppressDxr = policy.hasVisualMotion && !policy.registerDxr;

		if (suppressVelocity || suppressDxr) shader.PushDrawStateOverride(suppressVelocity, suppressDxr);

		const bool applyReceiveShadowOverride = !shader.IsShadowPass() && !shader.IsVelocityPass();
		if (applyReceiveShadowOverride)
		{
			// 影の境界線を出さないモデルは、受影強度をわずかに下げた値を目印として G-Buffer へ渡す。
			// DeferredLighting_PS.hlsl の IsShadowOutlineExemptReceiver と値をそろえること。
			constexpr float kShadowOutlineExemptReceive = 0.98f;
			shader.SetReceiveShadowStrength(mr.receiveShadow ? (mr.suppressShadowOutline ? kShadowOutlineExemptReceive : 1.0f) : 0.0f);
		}
		if (dissolveActive) shader.BeginDissolveScope(BuildDissolveParams(*dissolve, mr, dissolveAmount, static_cast<DirectX::XMMATRIX>(draw.world)));
		std::visit([&](auto&& m)
			{
				using T = std::decay_t<decltype(m)>;
				if constexpr (std::is_same_v<T, std::shared_ptr<ModelWork>>)
				{
					if (!m) return;
					shader.DrawModel(*m, static_cast<DirectX::XMMATRIX>(draw.world), static_cast<DirectX::XMMATRIX>(draw.prevWorld), drawColor);
				}
				else if constexpr (std::is_same_v<T, std::shared_ptr<ModelData>>)
				{
					if (!m) return;
					shader.DrawModel(*m, static_cast<DirectX::XMMATRIX>(draw.world), static_cast<DirectX::XMMATRIX>(draw.prevWorld), drawColor);
				}
			}, selectedModel);
		if (dissolveActive) shader.EndDissolveScope();
		if (applyReceiveShadowOverride) shader.SetReceiveShadowStrength(1.0f);
		if (suppressVelocity || suppressDxr) shader.PopDrawStateOverride(suppressVelocity, suppressDxr);
		shader.ClearMeshShaderLodSelectionForNextDraw();
	}

	template<class Renderer>
	void sys_RenderTransform::DrawAura(World& world, Entity e, cmp_ModelAura& aura, Renderer& mr, TransformComponent& tr)
	{
		if (!mr.enabled || !mr.HasModel()) return;
		// オーラのパスは本体と別の押し出し形状で clip できない。崩れている間に縁だけ浮いて残らないよう出さない。
		// ただし崩れ始めで一瞬に消すと「オーラが消える → 体が崩れる」の2段階に見えるため、
		// 本体の画素がまだほとんど欠けていない進行度の間に、なめらかに薄めて体の崩れへつなぐ。
		// フェード（アルファ）の時は本体も形を保ったまま薄くなるだけなので、オーラも同じ割合で薄めて最後まで付き合わせる。
		const cmp_ModelDissolve* dissolve = world.Get<cmp_ModelDissolve>(e);
		const float dissolveAmount = dissolve ? dissolve->ResolvedAmount() : 0.0f;
		const bool dissolveFade = dissolve &&
			dissolve->ResolvedLook().sweep == static_cast<int>(cmp_ModelDissolve::Sweep::Fade);
		if (!dissolveFade && dissolveAmount >= kAuraDissolveFadeEndAmount) return;
		if (dissolveAmount >= kDissolveFullyHiddenAmount) return;
		float auraDissolveScale = 1.0f;
		if (dissolveFade)
		{
			auraDissolveScale = 1.0f - std::clamp(dissolveAmount, 0.0f, 1.0f);
		}
		else if (dissolveAmount > kDissolveMinVisibleAmount)
		{
			const float t = std::clamp(dissolveAmount / kAuraDissolveFadeEndAmount, 0.0f, 1.0f);
			auraDissolveScale = 1.0f - t * t * (3.0f - 2.0f * t);
		}

		// 「空中に浮いている」の自動判定は、描画専用の浮遊が実際に効いているかで決める。
		// Transformを動かさない見た目だけの浮遊なので、位置からは判定できない。
		bool floating = false;
		if constexpr (std::is_same_v<std::remove_cv_t<std::remove_reference_t<Renderer>>, cmp_ModelRenderer>)
		{
			floating = mr.ambientVisualEnabled && mr.ambientFloatEnabled &&
				std::clamp(mr.ambientFloatFrequencyHz, 0.0f, 8.0f) > 0.0f &&
				(std::fabs(mr.ambientFloatAmplitude.x) > 1.0e-6f ||
				 std::fabs(mr.ambientFloatAmplitude.y) > 1.0e-6f ||
				 std::fabs(mr.ambientFloatAmplitude.z) > 1.0e-6f);
		}

		aura.ResolveForRenderer(mr.drawPhase, floating);
		if (!aura.m_resolvedVisible) return;

		cmp_ModelAura::Look look = aura.ResolvedLook();
		// 装置（cmp_DeviceLink）が実行時だけ掛ける明るさと色。設定値そのものは書き換えない。
		aura.ApplyRuntimeDrive(look);
		look.intensity *= auraDissolveScale;
		if (look.intensity <= 1.0e-4f) return;

		auto& shader = ShaderManager::Instance().Standard();

		DrawMatrices draw = BuildDrawMatrices(world, e, tr);
		if (!draw.valid) return;
		if constexpr (std::is_same_v<std::remove_cv_t<std::remove_reference_t<Renderer>>, cmp_ModelRenderer>)
		{
			// 見た目だけの浮遊にもオーラを付き合わせる。本体とオーラがずれないようにする。
			ApplyAmbientVisualFloat(world, e, mr, draw);
		}
		// オーラはVelocityにもDXRにも出さない。prevWorldを合わせて速度候補にしない。
		draw.prevWorld = draw.world;

		float cameraDistance = 0.0f;
		DirectX::XMFLOAT3 cameraPos{};
		if (shader.TryGetSceneCameraPosition(cameraPos) && RenderTransform_IsFiniteXMFLOAT3(cameraPos))
		{
			const float dx = draw.world._41 - cameraPos.x;
			const float dy = draw.world._42 - cameraPos.y;
			const float dz = draw.world._43 - cameraPos.z;
			const float distSq = dx * dx + dy * dy + dz * dz;
			cameraDistance = std::isfinite(distSq) ? std::sqrt(std::max(distSq, 0.0f)) : 0.0f;
		}
		// 消えきる距離を越えたモデルは、頂点を1つも流さずここで切る。
		if (look.fadeEndDistance > look.fadeStartDistance + 1.0e-3f && cameraDistance > look.fadeEndDistance) return;

		StandardShader::AuraParams params{};
		params.color = look.color;
		params.intensity = look.intensity;
		params.thickness = look.thickness;
		params.rimPower = look.rimPower;
		params.rimFloor = look.rimFloor;
		params.pulseHz = look.pulseHz;
		params.pulseDepth = look.pulseDepth;
		params.flowSpeed = look.flowSpeed;
		params.flowScale = look.flowScale;
		params.flowStrength = look.flowStrength;
		params.fadeStartDistance = look.fadeStartDistance;
		params.fadeEndDistance = look.fadeEndDistance;
		params.timeSeconds = aura.m_timeSeconds;
		params.throughWall = look.throughWall;
		params.bloom = look.bloom;

		const auto& selectedModel = mr.SelectModelForDraw(cameraDistance, false, shader);

		shader.PushDrawStateOverride(true, true);
		shader.BeginAuraScope(params);
		std::visit([&](auto&& m)
			{
				using T = std::decay_t<decltype(m)>;
				if constexpr (std::is_same_v<T, std::shared_ptr<ModelWork>> || std::is_same_v<T, std::shared_ptr<ModelData>>)
				{
					if (!m) return;
					shader.DrawModel(*m, static_cast<DirectX::XMMATRIX>(draw.world), static_cast<DirectX::XMMATRIX>(draw.prevWorld), mr.color);
				}
			}, selectedModel);
		shader.EndAuraScope();
		shader.PopDrawStateOverride(true, true);
		shader.ClearMeshShaderLodSelectionForNextDraw();
	}

	void sys_RenderTransform::DrawAllAuras(World& world)
	{
		auto& shader = ShaderManager::Instance().Standard();
		world.View<cmp_ModelAura, TransformComponent>(
			[&](Entity e, cmp_ModelAura& aura, TransformComponent& tr)
			{
				if (!aura.enabled) return;
				if (auto* deformable = world.Get<cmp_DeformableModelRenderer>(e))
				{
					ApplySphereMorphShaderParams(world, e, shader);
					DrawAura(world, e, aura, *deformable, tr);
					shader.ClearMeshDeformParams();
					return;
				}
				if (auto* model = world.Get<cmp_ModelRenderer>(e))
				{
					ApplySphereMorphShaderParams(world, e, shader);
					DrawAura(world, e, aura, *model, tr);
					shader.ClearMeshDeformParams();
				}
			});
		shader.ClearMeshDeformParams();
	}

	void sys_RenderTransform::DrawPolygon3DRenderer(World& world, Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr, DrawPhase3D pass)
	{
		if (!pr.enabled) return;
		if ((pr.drawPhase & pass) == None) return;
		if (!pr.EnsureMeshBuilt()) return;

		if ((pr.textureDirty || !pr.texture) && !pr.texturePath.empty() && !pr.m_editorLastTextureLoadFailed)
		{
			pr.LoadTextureFromPath(pr.texturePath);
		}

		auto& shader = ShaderManager::Instance().Standard();
		const MotionRenderPolicy policy = ResolveMotionRenderPolicy(world, e);
		if (policy.hasVisualMotion)
		{
			if (shader.IsShadowPass() && !policy.castShadow) return;
			if (shader.IsVelocityPass() && !policy.writeVelocity) return;
		}

		DrawMatrices draw = BuildDrawMatrices(world, e, tr);
		if (!draw.valid) return;
		if (policy.hasVisualMotion && !policy.writeVelocity) draw.prevWorld = draw.world;

		const bool suppressVelocity = policy.hasVisualMotion && !policy.writeVelocity;
		const bool suppressDxr = policy.hasVisualMotion && !policy.registerDxr;
		if (suppressVelocity || suppressDxr) shader.PushDrawStateOverride(suppressVelocity, suppressDxr);
		shader.DrawPolygon(pr.polygon, static_cast<DirectX::XMMATRIX>(draw.world), static_cast<DirectX::XMMATRIX>(draw.prevWorld), pr.color);
		if (suppressVelocity || suppressDxr) shader.PopDrawStateOverride(suppressVelocity, suppressDxr);
	}

	template<class Renderer>
	void sys_RenderTransform::DrawSelectedRendererOutline(World& world, Entity e, Renderer& mr, TransformComponent& tr, const DirectX::XMFLOAT4& outlineColor)
	{
		if (!mr.enabled || !mr.HasModel()) return;

		auto& shader = ShaderManager::Instance().Standard();
		DrawMatrices draw = BuildDrawMatrices(world, e, tr);
		if (!draw.valid) return;
		if constexpr (std::is_same_v<std::remove_cv_t<std::remove_reference_t<Renderer>>, cmp_ModelRenderer>)
		{
			ApplyAmbientVisualFloat(world, e, mr, draw);
			draw.prevWorld = draw.world;
		}

		float cameraDistance = 0.0f;
		DirectX::XMFLOAT3 cameraPos{};
		if (shader.TryGetSceneCameraPosition(cameraPos) && RenderTransform_IsFiniteXMFLOAT3(cameraPos))
		{
			const float dx = draw.world._41 - cameraPos.x;
			const float dy = draw.world._42 - cameraPos.y;
			const float dz = draw.world._43 - cameraPos.z;
			const float distSq = dx * dx + dy * dy + dz * dz;
			cameraDistance = std::isfinite(distSq) ? std::sqrt(std::max(distSq, 0.0f)) : 0.0f;
		}

		const auto& selectedModel = mr.SelectModelForDraw(cameraDistance, false, shader);
		shader.BeginEditorOutlineScope(outlineColor);
		std::visit([&](auto&& model)
		{
			using T = std::decay_t<decltype(model)>;
			if constexpr (std::is_same_v<T, std::shared_ptr<ModelWork>> || std::is_same_v<T, std::shared_ptr<ModelData>>)
			{
				if (model) shader.DrawModel(*model, static_cast<DirectX::XMMATRIX>(draw.world), static_cast<DirectX::XMMATRIX>(draw.prevWorld), outlineColor);
			}
		}, selectedModel);
		shader.EndEditorOutlineScope();
		shader.ClearMeshShaderLodSelectionForNextDraw();
	}

	void sys_RenderTransform::DrawSelectedPolygonOutline(World& world, Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr, const DirectX::XMFLOAT4& outlineColor)
	{
		if (!pr.enabled || !pr.EnsureMeshBuilt()) return;

		if ((pr.textureDirty || !pr.texture) && !pr.texturePath.empty() && !pr.m_editorLastTextureLoadFailed)
		{
			pr.LoadTextureFromPath(pr.texturePath);
		}

		DrawMatrices draw = BuildDrawMatrices(world, e, tr);
		if (!draw.valid) return;

		auto& shader = ShaderManager::Instance().Standard();
		shader.BeginEditorOutlineScope(outlineColor);
		shader.DrawPolygon(pr.polygon, static_cast<DirectX::XMMATRIX>(draw.world), static_cast<DirectX::XMMATRIX>(draw.prevWorld), outlineColor);
		shader.EndEditorOutlineScope();
	}

	void sys_RenderTransform::QueueSelectedEntityOutlines(World& world)
	{
		if (s_editorOutlineQueuedThisFrame) return;
		// Play中でもFreeCamera(F2)がActiveなら、選択モデルのアウトラインを表示する。
		if (!EditorViewportPickAllowed()) return;
		if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
		if (!EditorRuntimeState::IsEditorUiVisible()) return;

		const Entity primary = EditorBridge::Selection::HasEcs() ? EditorBridge::Selection::GetEcs() : Entity{};
		for (const Entity e : EditorBridge::Selection::GetSelectedEcsEntities())
		{
			if (!e.IsValid() || !world.IsAlive(e)) continue;
			auto* tr = world.Get<TransformComponent>(e);
			if (!tr) continue;
			const DirectX::XMFLOAT4 color = (e == primary) ? s_primaryOutlineColor : s_secondaryOutlineColor;

			if (auto* terrain = world.Get<cmp_TerrainRenderer>(e))
			{
				// Terrain selection never submits a second full mesh pass. Even a 257 x 257
				// height field is drawn through many chunks and render phases, so an outline
				// pass can make camera movement alternate between GPU-light and GPU-heavy frames.
				// The viewport brush ring is the terrain selection feedback instead.
				(void)terrain;
			}
			else if (auto* deform = world.Get<cmp_DeformableModelRenderer>(e))
			{
				auto& shader = ShaderManager::Instance().Standard();
				if (!ApplySphereMorphShaderParams(world, e, shader))
				{
					shader.SetMeshDeformParams(
						deform->GetMeshDeform0ForDraw(), deform->GetMeshDeform1(), deform->GetMeshDeform2(),
						deform->GetMeshDeform3(), deform->GetMeshDeform4(), deform->GetMeshDeform5(),
						deform->GetMeshDeformWindMask(), deform->deformTargetPart, deform->GetDeformTargetPartMaskForShader());
				}
				DrawSelectedRendererOutline(world, e, *deform, *tr, color);
				shader.ClearMeshDeformParams();
			}
			else if (auto* model = world.Get<cmp_ModelRenderer>(e))
			{
				auto& shader = ShaderManager::Instance().Standard();
				ApplySphereMorphShaderParams(world, e, shader);
				DrawSelectedRendererOutline(world, e, *model, *tr, color);
				shader.ClearMeshDeformParams();
			}
			else if (auto* polygon = world.Get<cmp_Polygon3DRenderer>(e))
			{
				DrawSelectedPolygonOutline(world, e, *polygon, *tr, color);
			}
		}

		s_editorOutlineQueuedThisFrame = true;
	}

	bool sys_RenderTransform::EditorViewportPickAllowed()
	{
		if (!EditorRuntimeState::IsPlayMode()) return true;
		return EditorBridge::FreeCamera::IsActiveCameraForFrame();
	}

	bool sys_RenderTransform::TerrainEditorMatrixChanged(
		const DirectX::XMFLOAT4X4& current,
		const DirectX::XMFLOAT4X4& cached,
		float epsilon)
	{
		const float* a = &current._11;
		const float* b = &cached._11;
		for (int i = 0; i < 16; ++i)
		{
			if (!std::isfinite(a[i]) || !std::isfinite(b[i]) ||
				std::fabs(a[i] - b[i]) > epsilon)
			{
				return true;
			}
		}
		return false;
	}

	sys_RenderTransform::ViewportRay3D sys_RenderTransform::BuildViewportRay3D(const EditorRuntimeState::GameViewport& viewport)
	{
		ViewportRay3D out{};
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return out;
		if (!viewport.valid || viewport.width <= 1.0f || viewport.height <= 1.0f) return out;

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const float vx = mouse.x - viewport.x;
		const float vy = mouse.y - viewport.y;
		if (!std::isfinite(vx) || !std::isfinite(vy)) return out;
		if (vx < 0.0f || vy < 0.0f || vx > viewport.width || vy > viewport.height) return out;

		const DirectX::XMMATRIX view = static_cast<DirectX::XMMATRIX>(camera->GetCameraViewMatrix());
		const DirectX::XMMATRIX proj = static_cast<DirectX::XMMATRIX>(camera->GetProjMatrix());
		const DirectX::XMMATRIX world = DirectX::XMMatrixIdentity();

		const DirectX::XMVECTOR nearPoint = DirectX::XMVector3Unproject(
			DirectX::XMVectorSet(vx, vy, 0.0f, 1.0f),
			0.0f, 0.0f, viewport.width, viewport.height, 0.0f, 1.0f, proj, view, world);
		const DirectX::XMVECTOR farPoint = DirectX::XMVector3Unproject(
			DirectX::XMVectorSet(vx, vy, 1.0f, 1.0f),
			0.0f, 0.0f, viewport.width, viewport.height, 0.0f, 1.0f, proj, view, world);

		DirectX::XMVECTOR dir = DirectX::XMVectorSubtract(farPoint, nearPoint);
		const float lenSq = DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(dir));
		if (!std::isfinite(lenSq) || lenSq <= 1.0e-8f) return out;

		out.origin = nearPoint;
		out.direction = DirectX::XMVector3Normalize(dir);
		out.valid = true;
		return out;
	}

	bool sys_RenderTransform::TransformRayToTerrainLocal(const Math::Matrix& world, const ViewportRay3D& ray, TerrainLocalRay& out)
	{
		DirectX::XMVECTOR determinant{};
		const DirectX::XMMATRIX inverseWorld = DirectX::XMMatrixInverse(&determinant, static_cast<DirectX::XMMATRIX>(world));
		const float det = DirectX::XMVectorGetX(determinant);
		if (!std::isfinite(det) || std::fabs(det) <= 1.0e-10f) return false;

		const DirectX::XMVECTOR localOriginV = DirectX::XMVector3TransformCoord(ray.origin, inverseWorld);
		DirectX::XMVECTOR localDirectionV = DirectX::XMVector3TransformNormal(ray.direction, inverseWorld);
		const float directionLength = DirectX::XMVectorGetX(DirectX::XMVector3Length(localDirectionV));
		if (!std::isfinite(directionLength) || directionLength <= 1.0e-8f) return false;
		localDirectionV = DirectX::XMVectorScale(localDirectionV, 1.0f / directionLength);
		DirectX::XMStoreFloat3(&out.origin, localOriginV);
		DirectX::XMStoreFloat3(&out.direction, localDirectionV);
		return true;
	}

	bool sys_RenderTransform::ClipRayToTerrainBounds(const cmp_TerrainRenderer& terrain, const TerrainLocalRay& ray, float& tEnter, float& tExit)
	{
		const float halfX = terrain.sizeX * 0.5f;
		const float halfZ = terrain.sizeZ * 0.5f;
		tEnter = 0.0f;
		tExit = (std::numeric_limits<float>::max)();
		const auto clipAxis = [&](float o, float d, float mn, float mx) -> bool
		{
			if (std::fabs(d) <= 1.0e-8f) return o >= mn && o <= mx;
			float t0 = (mn - o) / d;
			float t1 = (mx - o) / d;
			if (t0 > t1) std::swap(t0, t1);
			tEnter = std::max(tEnter, t0);
			tExit = std::min(tExit, t1);
			return tEnter <= tExit;
		};
		return clipAxis(ray.origin.x, ray.direction.x, -halfX, halfX) &&
			clipAxis(ray.origin.y, ray.direction.y, terrain.minHeight - 0.5f, terrain.maxHeight + 0.5f) &&
			clipAxis(ray.origin.z, ray.direction.z, -halfZ, halfZ) &&
			std::isfinite(tEnter) && std::isfinite(tExit) && tExit >= 0.0f;
	}

	bool sys_RenderTransform::MarchTerrainHeightfield(const cmp_TerrainRenderer& terrain, const TerrainLocalRay& ray,
		float tEnter, float tExit, DirectX::XMFLOAT3& outLocalHit)
	{
		const auto signedHeightDistance = [&](float t) -> float
		{
			const auto point = ray.PointAt(t);
			return point.y - terrain.SampleHeight(point.x, point.z);
		};
		const auto hitAt = [&](float t)
		{
			outLocalHit = ray.PointAt(t);
			outLocalHit.y = terrain.SampleHeight(outLocalHit.x, outLocalHit.z);
			return true;
		};

		const DirectX::XMFLOAT3 entry = ray.PointAt(tEnter);
		const DirectX::XMFLOAT3 exit = ray.PointAt(tExit);
		const float cellSizeX = terrain.sizeX / static_cast<float>(std::max(terrain.resolutionX - 1, 1));
		const float cellSizeZ = terrain.sizeZ / static_cast<float>(std::max(terrain.resolutionZ - 1, 1));
		const float crossedCellsX = std::fabs(exit.x - entry.x) / std::max(cellSizeX, 1.0e-4f);
		const float crossedCellsZ = std::fabs(exit.z - entry.z) / std::max(cellSizeZ, 1.0e-4f);
		// The old fixed resolution*2 march performed hundreds of height samples even
		// for a nearly vertical editor ray. Scale work by the cells actually crossed.
		const int steps = std::clamp(
			static_cast<int>(std::ceil(std::max(crossedCellsX, crossedCellsZ) * 0.125f)) + 12, 12, 40);

		float previousT = tEnter;
		float previousValue = signedHeightDistance(previousT);
		if (std::fabs(previousValue) <= 1.0e-4f) return hitAt(previousT);

		const auto sameSide = [](float a, float b) { return (a >= 0.0f && b >= 0.0f) || (a <= 0.0f && b <= 0.0f); };
		for (int step = 1; step <= steps; ++step)
		{
			const float alpha = static_cast<float>(step) / static_cast<float>(steps);
			const float currentT = tEnter + (tExit - tEnter) * alpha;
			const float currentValue = signedHeightDistance(currentT);
			if ((previousValue >= 0.0f && currentValue <= 0.0f) || (previousValue <= 0.0f && currentValue >= 0.0f))
			{
				float low = previousT;
				float high = currentT;
				float lowValue = previousValue;
				for (int iteration = 0; iteration < 9; ++iteration)
				{
					const float middle = (low + high) * 0.5f;
					const float middleValue = signedHeightDistance(middle);
					if (sameSide(lowValue, middleValue))
					{
						low = middle;
						lowValue = middleValue;
					}
					else
					{
						high = middle;
					}
				}
				return hitAt((low + high) * 0.5f);
			}
			previousT = currentT;
			previousValue = currentValue;
		}
		return false;
	}

	bool sys_RenderTransform::ProjectRayOntoTerrainEdge(const cmp_TerrainRenderer& terrain, const TerrainLocalRay& ray,
		float outsideMarginX, float outsideMarginZ, DirectX::XMFLOAT3& outLocalHit)
	{
		outsideMarginX = std::max(outsideMarginX, 0.0f);
		outsideMarginZ = std::max(outsideMarginZ, 0.0f);
		if ((outsideMarginX <= 0.0f && outsideMarginZ <= 0.0f) || std::fabs(ray.direction.y) <= 1.0e-7f) return false;

		const float halfX = terrain.sizeX * 0.5f;
		const float halfZ = terrain.sizeZ * 0.5f;
		float targetY = terrain.SampleHeight(std::clamp(ray.origin.x, -halfX, halfX), std::clamp(ray.origin.z, -halfZ, halfZ));
		for (int iteration = 0; iteration < 3; ++iteration)
		{
			const float t = (targetY - ray.origin.y) / ray.direction.y;
			if (!std::isfinite(t) || t < 0.0f) return false;
			const DirectX::XMFLOAT3 edgePoint = ray.PointAt(t);
			targetY = terrain.SampleHeight(std::clamp(edgePoint.x, -halfX, halfX), std::clamp(edgePoint.z, -halfZ, halfZ));
		}
		const float finalT = (targetY - ray.origin.y) / ray.direction.y;
		if (!std::isfinite(finalT) || finalT < 0.0f) return false;
		const DirectX::XMFLOAT3 edgePoint = ray.PointAt(finalT);
		if (edgePoint.x < -halfX - outsideMarginX || edgePoint.x > halfX + outsideMarginX ||
			edgePoint.z < -halfZ - outsideMarginZ || edgePoint.z > halfZ + outsideMarginZ)
		{
			return false;
		}
		outLocalHit = edgePoint;
		outLocalHit.y = targetY;
		return true;
	}

	bool sys_RenderTransform::RaycastTerrainHeightfieldLocal(
		const cmp_TerrainRenderer& terrain,
		const Math::Matrix& world,
		const ViewportRay3D& ray,
		DirectX::XMFLOAT3& outLocalHit,
		float outsideMarginX,
		float outsideMarginZ)
	{
		if (!ray.valid || terrain.resolutionX < 2 || terrain.resolutionZ < 2) return false;
		TerrainLocalRay localRay;
		if (!TransformRayToTerrainLocal(world, ray, localRay)) return false;

		float tEnter = 0.0f;
		float tExit = 0.0f;
		if (ClipRayToTerrainBounds(terrain, localRay, tEnter, tExit) &&
			MarchTerrainHeightfield(terrain, localRay, std::max(tEnter, 0.0f), tExit, outLocalHit))
		{
			return true;
		}
		return ProjectRayOntoTerrainEdge(terrain, localRay, outsideMarginX, outsideMarginZ, outLocalHit);
	}

	void sys_RenderTransform::TryPickTerrainHeightfield3D(
		World& world,
		Entity e,
		cmp_TerrainRenderer& terrain,
		TransformComponent& transform,
		const ViewportRay3D& ray,
		Pick3DResult& best)
	{
		if (!s_clickSelectEcs3D || !terrain.enabled || !ray.valid) return;
		if ((terrain.drawPhase & (Lit | Unlit | Bright)) == None) return;

		// Selection only needs the CPU height field. Never call EnsureTerrainBuilt() here:
		// doing so can create/upload a large terrain synchronously on a mouse click.
		const DrawMatrices draw = BuildDrawMatrices(world, e, transform);
		if (!draw.valid) return;

		DirectX::XMFLOAT3 localHit{};
		if (!RaycastTerrainHeightfieldLocal(terrain, draw.world, ray, localHit)) return;

		const DirectX::XMVECTOR worldHit = DirectX::XMVector3TransformCoord(
			DirectX::XMLoadFloat3(&localHit),
			static_cast<DirectX::XMMATRIX>(draw.world));
		const DirectX::XMVECTOR delta = DirectX::XMVectorSubtract(worldHit, ray.origin);
		const float distance = DirectX::XMVectorGetX(
			DirectX::XMVector3Dot(delta, ray.direction));
		if (!std::isfinite(distance) || distance < 0.0f || distance >= best.distance) return;

		best.distance = distance;
		best.entity = e;
		best.gameObject = nullptr;
	}

	void sys_RenderTransform::DrawTerrainBrushPreview(
		const cmp_TerrainRenderer& terrain,
		const DrawMatrices& draw,
		const EditorRuntimeState::GameViewport& viewport,
		const DirectX::XMFLOAT3& localCenter)
	{
		if (!viewport.drawList || !viewport.valid) return;
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return;

		const DirectX::XMMATRIX view = static_cast<DirectX::XMMATRIX>(camera->GetCameraViewMatrix());
		const DirectX::XMMATRIX proj = static_cast<DirectX::XMMATRIX>(camera->GetProjMatrix());
		const DirectX::XMMATRIX identity = DirectX::XMMatrixIdentity();
		const Math::Vector3 worldScale = RenderTransform_ExtractWorldScale(
			draw.world, Math::Vector3::One);
		const float scaleX = std::max(std::fabs(worldScale.x), 1.0e-4f);
		const float scaleY = std::max(std::fabs(worldScale.y), 1.0e-4f);
		const float scaleZ = std::max(std::fabs(worldScale.z), 1.0e-4f);
		const float localRadiusX = terrain.brushRadius / scaleX;
		const float localRadiusZ = terrain.brushRadius / scaleZ;
		const size_t terrainSampleCount =
			static_cast<size_t>(std::max(terrain.resolutionX, 2)) *
			static_cast<size_t>(std::max(terrain.resolutionZ, 2));
		const int segments = terrainSampleCount >= 50000u ? 32 : 48;
		ImVec2 previous{};
		bool previousValid = false;

		ImU32 color = IM_COL32(255, 218, 92, 235);
		switch (terrain.brushTool)
		{
		case cmp_TerrainRenderer::BrushTool::Lower:      color = IM_COL32(255, 105, 105, 235); break;
		case cmp_TerrainRenderer::BrushTool::Smooth:     color = IM_COL32(102, 226, 255, 235); break;
		case cmp_TerrainRenderer::BrushTool::Flatten:    color = IM_COL32(245, 245, 245, 235); break;
		case cmp_TerrainRenderer::BrushTool::PaintTexture: color = IM_COL32(125, 255, 155, 235); break;
		default: break;
		}

		for (int i = 0; i <= segments; ++i)
		{
			const float angle = DirectX::XM_2PI * static_cast<float>(i) / static_cast<float>(segments);
			const float x = localCenter.x + std::cos(angle) * localRadiusX;
			const float z = localCenter.z + std::sin(angle) * localRadiusZ;
			const float y = terrain.SampleHeight(x, z) + 0.035f / scaleY;
			const DirectX::XMVECTOR local = DirectX::XMVectorSet(x, y, z, 1.0f);
			const DirectX::XMVECTOR worldPoint = DirectX::XMVector3TransformCoord(local, static_cast<DirectX::XMMATRIX>(draw.world));
			const DirectX::XMVECTOR projected = DirectX::XMVector3Project(
				worldPoint, viewport.x, viewport.y, viewport.width, viewport.height, 0.0f, 1.0f, proj, view, identity);
			DirectX::XMFLOAT3 screen{};
			DirectX::XMStoreFloat3(&screen, projected);
			const bool valid = std::isfinite(screen.x) && std::isfinite(screen.y) && std::isfinite(screen.z) &&
				screen.z >= 0.0f && screen.z <= 1.0f;
			const ImVec2 current(screen.x, screen.y);
			if (valid && previousValid) viewport.drawList->AddLine(previous, current, color, 2.0f);
			previous = current;
			previousValid = valid;
		}
	}

	bool sys_RenderTransform::FinishTerrainStroke(World& world)
	{
		if (!s_terrainStrokeActive) return false;
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		bool recorded = false;
		if (scene && (&scene->GetECS() == &world) && s_terrainStrokeEntity.IsValid() && world.IsAlive(s_terrainStrokeEntity))
		{
			if (auto* terrain = world.Get<cmp_TerrainRenderer>(s_terrainStrokeEntity))
			{
				terrain->EndEditorStroke();
				// Afterは1回だけ通常Snapshotを取得し、BeforeはTerrain component内の
				// 軽量基準データで差し替える。開始クリック時のEntity全体JSON化をなくす。
				const Json after = scene->CaptureEditorECSObjectSnapshot(s_terrainStrokeEntity);
				Json before;
				if (terrain->BuildEditorStrokeUndoSnapshot(after, before))
				{
					std::vector<Entity> entities{ s_terrainStrokeEntity };
					std::vector<Json> beforeList{ std::move(before) };
					std::vector<Json> afterList{ after };
					recorded = EditorBridge::Undo::RecordGroupedEcsObjectEdits(
						scene, entities, beforeList, afterList, "Edit Terrain");
				}
			}
		}
		s_terrainStrokeActive = false;
		s_terrainStrokeEntity = {};
		s_terrainStrokeHasPreviousPoint = false;
		s_terrainStrokePreviousLocal = {};
		return recorded;
	}

	bool sys_RenderTransform::UpdateTerrainBrushEditor(World& world)
	{
		const auto cpuStart = std::chrono::steady_clock::now();
		const bool consumed = UpdateTerrainBrushEditorFrame(world);
		const float elapsedMs = static_cast<float>(
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpuStart).count());
		s_terrainEditorLastCpuMs = elapsedMs;
		s_terrainEditorPeakCpuMs = std::max(s_terrainEditorPeakCpuMs * 0.995f, elapsedMs);
		return consumed;
	}

	bool sys_RenderTransform::UpdateTerrainBrushEditorFrame(World& world)
	{
		if (!ImGui::GetCurrentContext()) return false;
		if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && s_terrainStrokeActive)
		{
			FinishTerrainStroke(world);
			EditorBridge::Selection::BlockViewportPickForCurrentFrame();
			return true;
		}

		const auto clearHover = []()
		{
			s_terrainHoverCacheInitialized = false;
			s_terrainHoverValid = false;
			return false;
		};
		if (!EditorBridge::Selection::HasEcs()) return clearHover();
		const Entity entity = EditorBridge::Selection::GetEcs();
		if (!entity.IsValid() || !world.IsAlive(entity)) return false;
		auto* terrain = world.Get<cmp_TerrainRenderer>(entity);
		auto* transform = world.Get<TransformComponent>(entity);
		if (!terrain || !transform || !terrain->enabled || !terrain->editEnabled) return clearHover();

		const bool continuingStroke =
			s_terrainStrokeActive && s_terrainStrokeEntity == entity && ImGui::IsMouseDown(ImGuiMouseButton_Left);
		const bool strokeStartRequested = !s_terrainStrokeActive && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
		const bool cameraNavigation =
			ImGui::IsMouseDown(ImGuiMouseButton_Right) || ImGui::IsMouseDown(ImGuiMouseButton_Middle);

		// The Game image is an active ImGui item while dragging. Permit terrain hover and
		// camera navigation, but do not steal interaction from unrelated widgets/gizmos.
		if (!continuingStroke && !strokeStartRequested && !cameraNavigation &&
			(ImGui::IsAnyItemActive() || ImGuizmo::IsUsing()))
		{
			return false;
		}

		const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
		if (!gameViewport.IsValid()) return continuingStroke;
		const auto& viewport = gameViewport;
		if (!viewport.hovered && !continuingStroke && !cameraNavigation) return false;

		// Hover/brush uses the CPU height field only. Never force mesh/texture creation from
		// selection; normal render/update phases own GPU resource work.
		const DrawMatrices draw = BuildDrawMatrices(world, entity, *transform);
		if (!draw.valid) return false;
		const Camera* activeCamera = Camera::GetActiveCamera();
		if (!activeCamera) return continuingStroke;

		const Math::Vector3 terrainWorldScale = RenderTransform_ExtractWorldScale(draw.world, transform->transform.scale);
		const bool forceRaycast = continuingStroke || strokeStartRequested;
		RefreshTerrainHoverHit(entity, *terrain, draw, viewport, *activeCamera, terrainWorldScale, cameraNavigation, forceRaycast);
		if (!s_terrainHoverValid || s_terrainHoverEntity != entity) return continuingStroke;
		const DirectX::XMFLOAT3 local = s_terrainHoverLocal;

		EditorBridge::Selection::BlockViewportPickForCurrentFrame();
		if (strokeStartRequested && !s_terrainStrokeActive && viewport.hovered)
		{
			BaseScene* scene = SceneManager::Instance().GetCurrentScene();
			if (scene && (&scene->GetECS() == &world))
			{
				terrain->BeginEditorStroke();
				s_terrainStrokeEntity = entity;
				s_terrainStrokeActive = true;
				s_terrainStrokeHasPreviousPoint = false;
				s_terrainStrokePreviousLocal = local;
			}
		}

		// Keep the editing circle visible in idle and while navigating the camera. The hit
		// calculation is throttled/cached, but projection uses the current camera each frame.
		if (EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport)) DrawTerrainBrushPreview(*terrain, draw, viewport, local);

		if (!s_terrainStrokeActive || s_terrainStrokeEntity != entity || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
			return false;

		const bool invert = ImGui::GetIO().KeyShift;
		const float frameDelta = std::clamp(ImGui::GetIO().DeltaTime, 1.0f / 240.0f, 0.1f);
		const DirectX::XMFLOAT3 start = ResolveTerrainStrokeSegmentStart(*terrain, local, terrainWorldScale);
		terrain->ApplyBrushSegment(
			start.x, start.z, local.x, local.z, frameDelta, invert,
			terrainWorldScale.x, terrainWorldScale.y, terrainWorldScale.z);
		s_terrainStrokePreviousLocal = local;
		s_terrainStrokeHasPreviousPoint = true;
		return true;
	}

	void sys_RenderTransform::RefreshTerrainHoverHit(Entity entity, const cmp_TerrainRenderer& terrain, const DrawMatrices& draw,
		const EditorRuntimeState::GameViewport& viewport, const Camera& camera, const Math::Vector3& terrainWorldScale,
		bool cameraNavigation, bool forceRaycast)
	{
		DirectX::XMFLOAT4X4 worldStored{};
		DirectX::XMFLOAT4X4 viewStored{};
		DirectX::XMFLOAT4X4 projStored{};
		DirectX::XMStoreFloat4x4(&worldStored, static_cast<DirectX::XMMATRIX>(draw.world));
		DirectX::XMStoreFloat4x4(&viewStored, static_cast<DirectX::XMMATRIX>(camera.GetCameraViewMatrix()));
		DirectX::XMStoreFloat4x4(&projStored, static_cast<DirectX::XMMATRIX>(camera.GetProjMatrix()));

		const ImVec2 mouse = ImGui::GetIO().MousePos;
		const float dx = mouse.x - s_terrainHoverMouse.x;
		const float dy = mouse.y - s_terrainHoverMouse.y;
		const bool mouseMoved = !std::isfinite(dx) || !std::isfinite(dy) || dx * dx + dy * dy > 0.25f;
		const bool matricesChanged =
			TerrainEditorMatrixChanged(worldStored, s_terrainHoverWorld, 1.0e-5f) ||
			TerrainEditorMatrixChanged(viewStored, s_terrainHoverView, 1.0e-5f) ||
			TerrainEditorMatrixChanged(projStored, s_terrainHoverProj, 1.0e-4f);
		const bool identityChanged =
			!s_terrainHoverCacheInitialized || s_terrainHoverEntity != entity ||
			s_terrainHoverGeometryRevision != terrain.geometryRevision;
		const double now = ImGui::GetTime();
		const double minRaycastInterval = cameraNavigation ? (1.0 / 20.0) : (1.0 / 60.0);
		const bool intervalReady = (now - s_terrainHoverLastRaycastTime) >= minRaycastInterval;
		if (!forceRaycast && !identityChanged && !((mouseMoved || matricesChanged) && intervalReady)) return;

		s_terrainHoverLastRaycastTime = now;
		const ViewportRay3D ray = BuildViewportRay3D(viewport);
		DirectX::XMFLOAT3 hit{};
		bool hitTerrain = false;
		if (ray.valid)
		{
			const float brushMarginX = terrain.brushRadius / std::max(std::fabs(terrainWorldScale.x), 1.0e-4f);
			const float brushMarginZ = terrain.brushRadius / std::max(std::fabs(terrainWorldScale.z), 1.0e-4f);
			hitTerrain = RaycastTerrainHeightfieldLocal(terrain, draw.world, ray, hit, brushMarginX, brushMarginZ);
		}
		s_terrainHoverCacheInitialized = true;
		s_terrainHoverValid = hitTerrain;
		s_terrainHoverEntity = entity;
		if (hitTerrain) s_terrainHoverLocal = hit;
		s_terrainHoverMouse = mouse;
		s_terrainHoverWorld = worldStored;
		s_terrainHoverView = viewStored;
		s_terrainHoverProj = projStored;
		s_terrainHoverGeometryRevision = terrain.geometryRevision;
		if (!hitTerrain) s_terrainStrokeHasPreviousPoint = false;
	}

	DirectX::XMFLOAT3 sys_RenderTransform::ResolveTerrainStrokeSegmentStart(const cmp_TerrainRenderer& terrain,
		const DirectX::XMFLOAT3& local, const Math::Vector3& terrainWorldScale)
	{
		if (!s_terrainStrokeHasPreviousPoint) return local;
		const DirectX::XMFLOAT3 start = s_terrainStrokePreviousLocal;
		const float scaleX = std::max(std::fabs(terrainWorldScale.x), 1.0e-4f);
		const float scaleZ = std::max(std::fabs(terrainWorldScale.z), 1.0e-4f);
		const float worldDeltaX = (local.x - start.x) * std::fabs(terrainWorldScale.x);
		const float worldDeltaZ = (local.z - start.z) * std::fabs(terrainWorldScale.z);
		const float segmentDistanceSquared = worldDeltaX * worldDeltaX + worldDeltaZ * worldDeltaZ;
		const float cellWorldX = terrain.sizeX / static_cast<float>(std::max(terrain.resolutionX - 1, 1)) * scaleX;
		const float cellWorldZ = terrain.sizeZ / static_cast<float>(std::max(terrain.resolutionZ - 1, 1)) * scaleZ;
		const float maxContinuousDistance = std::max(
			terrain.brushRadius * terrain.strokeDiscontinuityDistanceMultiplier, std::max(cellWorldX, cellWorldZ) * 8.0f);
		if (!std::isfinite(segmentDistanceSquared) || segmentDistanceSquared > maxContinuousDistance * maxContinuousDistance)
			return local;
		return start;
	}

	bool sys_RenderTransform::IntersectRayTriangle3D(const ViewportRay3D& ray,
		DirectX::XMVECTOR v0, DirectX::XMVECTOR v1, DirectX::XMVECTOR v2, float& outDistance)
	{
		if (!ray.valid) return false;
		constexpr float eps = 1.0e-6f;
		const DirectX::XMVECTOR e1 = DirectX::XMVectorSubtract(v1, v0);
		const DirectX::XMVECTOR e2 = DirectX::XMVectorSubtract(v2, v0);
		const DirectX::XMVECTOR p = DirectX::XMVector3Cross(ray.direction, e2);
		const float det = DirectX::XMVectorGetX(DirectX::XMVector3Dot(e1, p));
		if (std::fabs(det) < eps) return false;

		const float invDet = 1.0f / det;
		const DirectX::XMVECTOR tvec = DirectX::XMVectorSubtract(ray.origin, v0);
		const float u = DirectX::XMVectorGetX(DirectX::XMVector3Dot(tvec, p)) * invDet;
		if (u < 0.0f || u > 1.0f) return false;

		const DirectX::XMVECTOR q = DirectX::XMVector3Cross(tvec, e1);
		const float v = DirectX::XMVectorGetX(DirectX::XMVector3Dot(ray.direction, q)) * invDet;
		if (v < 0.0f || u + v > 1.0f) return false;

		const float t = DirectX::XMVectorGetX(DirectX::XMVector3Dot(e2, q)) * invDet;
		if (!std::isfinite(t) || t < 0.0f) return false;
		outDistance = t;
		return true;
	}

	void sys_RenderTransform::TryPickModelRenderer3D(World& world, Entity e, cmp_ModelRenderer& mr, TransformComponent& tr,
		const ViewportRay3D& ray, Pick3DResult& best)
	{
		if (!s_clickSelectEcs3D) return;
		if (!mr.enabled || !mr.HasModel()) return;
		if ((mr.drawPhase & (Lit | Unlit | Bright)) == None) return;

		DrawMatrices draw = BuildDrawMatrices(world, e, tr);
		if (!draw.valid) return;

		float t = 0.0f;
		bool hit = false;
		if (const auto work = mr.GetModelWorkShared())
		{
			hit = ModelRaycast::Raycast(*work, static_cast<DirectX::XMMATRIX>(draw.world), ray.origin, ray.direction, t);
		}
		else if (const auto model = mr.GetModelDataShared())
		{
			hit = ModelRaycast::Raycast(*model, static_cast<DirectX::XMMATRIX>(draw.world), ray.origin, ray.direction, t);
			// GPU deform meshes can move outside the undeformed CPU triangles. Keep the
			// old model-bounds test only as a deform-renderer fallback.
			if (!hit && world.Has<cmp_DeformableModelRenderer>(e))
			{
				hit = ModelRaycast::RaycastBounds(*model, static_cast<DirectX::XMMATRIX>(draw.world),
					ray.origin, ray.direction, (std::max)(0.1f, s_modelPickRadiusScale), t);
			}
		}

		if (hit && t < best.distance)
		{
			best.distance = t;
			best.entity = e;
			best.gameObject = nullptr;
		}
	}

	void sys_RenderTransform::TryPickPolygon3D(World& world, Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr,
		const ViewportRay3D& ray, Pick3DResult& best)
	{
		if (!s_clickSelectEcs3D) return;
		if (!pr.enabled || pr.vertices.size() < 3) return;
		if ((pr.drawPhase & (Lit | Unlit | Bright)) == None) return;

		DrawMatrices draw = BuildDrawMatrices(world, e, tr);
		if (!draw.valid) return;
		const DirectX::XMMATRIX worldM = static_cast<DirectX::XMMATRIX>(draw.world);

		const DirectX::XMVECTOR v0 = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&pr.vertices[0].position), worldM);
		for (size_t i = 1; i + 1 < pr.vertices.size(); ++i)
		{
			const DirectX::XMVECTOR v1 = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&pr.vertices[i].position), worldM);
			const DirectX::XMVECTOR v2 = DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&pr.vertices[i + 1].position), worldM);
			float t = 0.0f;
			if (IntersectRayTriangle3D(ray, v0, v1, v2, t) && t < best.distance)
			{
				best.distance = t;
				best.entity = e;
				best.gameObject = nullptr;
			}
		}
	}

	void sys_RenderTransform::TryPickGameObjects3D(const ViewportRay3D& ray, Pick3DResult& best)
	{
		if (!s_clickSelectGameObject3D) return;
		BaseScene* scene = SceneManager::Instance().GetCurrentScene();
		if (!scene) return;

		DirectX::XMFLOAT3 origin{};
		DirectX::XMFLOAT3 direction{};
		DirectX::XMStoreFloat3(&origin, ray.origin);
		DirectX::XMStoreFloat3(&direction, ray.direction);

		for (const auto& obj : scene->GetGameObjects())
		{
			GameObject* go = obj.get();
			if (!go || go->IsDestroyed()) continue;
			if (go->GetDrawPhase() == None) continue;

			float t = 0.0f;
			if (go->EditorRaycast(origin, direction, t) && std::isfinite(t) && t >= 0.0f && t < best.distance)
			{
				best.distance = t;
				best.entity = {};
				best.gameObject = go;
			}
		}
	}

	void sys_RenderTransform::UpdateClickSelect3D(World& world)
	{
		if (!s_clickSelect3D) return;
		if (!ImGui::GetCurrentContext()) return;
		if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
		// Play中でもFreeCamera(F2)がActiveならエディタと同様にクリック選択を許可する。
		if (!EditorViewportPickAllowed()) return;
		if (ImGui::IsAnyItemActive() || ImGuizmo::IsUsing()) return;
		const bool leftClick = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
		const bool rightClick = s_rightClickSelect3D &&
			ImGui::IsMouseClicked(ImGuiMouseButton_Right);
		if (!leftClick && !rightClick) return;

		const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
		if (!gameViewport.IsValid()) return;
		const auto& viewport = gameViewport;
		if (!viewport.hovered) return;

		ViewportRay3D ray = BuildViewportRay3D(viewport);
		if (!ray.valid) return;

		EditorBridge::Selection::NotifyViewportPickClick(leftClick && s_clear3DSelectionOnEmptyClick, rightClick);
		Pick3DResult best{};

		world.ViewAll<cmp_TerrainRenderer, TransformComponent>([&](Entity e, cmp_TerrainRenderer& terrain, TransformComponent& tr)
		{
			TryPickTerrainHeightfield3D(world, e, terrain, tr, ray, best);
		});

		world.ViewAll<cmp_DeformableModelRenderer, TransformComponent>([&](Entity e, cmp_DeformableModelRenderer& mr, TransformComponent& tr)
		{
			TryPickModelRenderer3D(world, e, mr, tr, ray, best);
		});

		world.ViewAll<cmp_ModelRenderer, TransformComponent>([&](Entity e, cmp_ModelRenderer& mr, TransformComponent& tr)
		{
			if (world.Has<cmp_DeformableModelRenderer>(e)) return;
			TryPickModelRenderer3D(world, e, mr, tr, ray, best);
		});

		world.ViewAll<cmp_Polygon3DRenderer, TransformComponent>([&](Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr)
		{
			TryPickPolygon3D(world, e, pr, tr, ray, best);
		});

		TryPickGameObjects3D(ray, best);

		if (best.entity.IsValid())
		{
			EditorBridge::Selection::SubmitEcsWorldPick(best.entity, best.distance);
		}
		else if (best.gameObject)
		{
			EditorBridge::Selection::SubmitGameObjectWorldPick(best.gameObject, best.distance);
		}
	}

	void sys_RenderTransform::Draw3DPickerDebugWindow()
	{
		if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
		if (!EditorRuntimeState::IsEditorUiVisible()) return;

		ImGui::Begin("デバッグ###Debug");
		if (ImGui::CollapsingHeader("3D 表示クリック選択###3D View Click Select"))
		{
			ImGui::Checkbox("クリック選択 3D###Click Select 3D", &s_clickSelect3D);
			ImGui::SameLine();
			ImGui::Checkbox("ECS", &s_clickSelectEcs3D);
			ImGui::SameLine();
			ImGui::Checkbox("GameObject", &s_clickSelectGameObject3D);
			ImGui::Checkbox("on Empty クリックをクリア###Clear on Empty Click", &s_clear3DSelectionOnEmptyClick);
			ImGui::Checkbox("右クリックワールド選ぶ###Right Click World Pick", &s_rightClickSelect3D);
			ImGui::DragFloat("モデル選ぶ半径拡大率###Model Pick Radius Scale", &s_modelPickRadiusScale, 0.01f, 0.1f, 5.0f, "%.2f");
			ImGui::TextDisabled("Terrainのカクつき対策: CleanRecovery-v1");
			ImGui::TextDisabled("Terrainの選択はCPU高さフィールドを直接使います。右クリックのワールド選択は無効にし、カメラ操作時にシーンを全探索しないようにします。");
			ImGui::TextDisabled("モデル選択にはCPU三角形（ModelWorkのスキン姿勢を含む）を使用します。変形メッシュは境界判定にフォールバックし、GameObjectでは正確な描画ヒット判定で上書きできます。");
			ImGui::Text("Terrain編集CPU: %.3f ms（最大 %.3f ms）",
				s_terrainEditorLastCpuMs, s_terrainEditorPeakCpuMs);
		}
		ImGui::End();
	}

	SystemPhaseMask sys_RenderTransform::GetPhaseMask() const
	{
		// Transform hierarchy is render preparation. Rebuilding it from every Draw pass
		// multiplies the same work by Shadow/Lit/Cartoon/Unlit/Bright and Velocity passes.
		return PhaseBit(SystemPhase::PostUpdate) |
			PhaseBit(SystemPhase::EditorPreview) |
			PhaseBit(SystemPhase::PreDraw) |
			PhaseBit(SystemPhase::Draw) |
			PhaseBit(SystemPhase::ExportToEditor);
	}

	void sys_RenderTransform::PostUpdate(World& world, float dt)
	{
		// Runtime path. Terrain updates are coalesced and uploaded before drawing.
		// F5直後だけは編集用の待機時間・分割合成を無視して完全生成する。
		// これにより、Play開始後に数Frame白く表示されてからTextureが付く現象を防ぐ。
		const bool playMode = EditorRuntimeState::IsPlayMode();
		const bool forceInitialPlayPreparation =
			world.IsInitializationPass() ||
			// 1Frameで終わらないTerrainは、Readyになるまで毎Frame初期準備を継続する。
			// 以前はm_terrainWasPlayModeがtrueになった2Frame目からforceが外れ、
			// Stage2-1/2-3で地形だけ後追い表示されていた。
			(playMode && !m_terrainPlayResourcesPrepared);
		bool allTerrainResourcesReady = true;
		world.View<cmp_TerrainRenderer>(
			[&](Entity entity, cmp_TerrainRenderer& terrain)
			{
				if (!terrain.enabled) return;
				const bool updated = terrain.TickDeferredUpdates(dt, forceInitialPlayPreparation);
				// MeshだけでなくDirect Atlas / Weight Map / Blended Textureまで
				// 実際に描画できる状態かを毎Frame確認する。
				const bool drawable = terrain.EnsureTerrainBuilt();
				allTerrainResourcesReady = allTerrainResourcesReady && updated && drawable;
				if (terrain.ConsumeColliderRebuildRequest())
				{
					if (auto* collider = world.Get<cmp_Collider>(entity))
					{
						++collider->version;
						if (collider->version == 0) collider->version = 1;
					}
				}
			});

		if (playMode && allTerrainResourcesReady)
		{
			m_terrainPlayResourcesPrepared = true;
		}

		// Scene切替のIris/FadeInは、Terrainが後から追い掛けて表示されないよう
		// このReady通知がtrueになるまで完全に閉じた状態を維持する。
		SceneManager::Instance().ReportCurrentSceneVisualResourcesReady(
			&world, allTerrainResourcesReady);
		m_terrainWasPlayMode = playMode;
	}

	void sys_RenderTransform::EditorPreview(World& world, float dt)
	{
		// 次にF5でPlayへ入る際、現在の編集結果を描画前にもう一度確定する。
		// Editor構成によってPostUpdateとEditorPreviewの両方が通っても、Edit中に
		// 毎Frame同期生成しないよう、実際にPlayへ遷移した瞬間だけforceする。
		if (!EditorRuntimeState::IsPlayMode())
		{
			m_terrainPlayResourcesPrepared = false;
			m_terrainWasPlayMode = false;
		}

		// Editor path. During a stroke, mesh and texture updates run at bounded rates.
		// Collider revision is changed only after the latest CPU/GPU mesh is ready.
		world.View<cmp_TerrainRenderer>(
			[&](Entity entity, cmp_TerrainRenderer& terrain)
			{
				if (!terrain.enabled) return;
				terrain.TickDeferredUpdates(dt, false);
				if (terrain.ConsumeColliderRebuildRequest())
				{
					if (auto* collider = world.Get<cmp_Collider>(entity))
					{
						++collider->version;
						if (collider->version == 0) collider->version = 1;
					}
				}
			});
	}

	void sys_RenderTransform::PreDraw(World& world)
	{
		s_editorOutlineQueuedThisFrame = false;
		// ImGui/hot-reload direct Transform edits are finalized once immediately before rendering.
		// Every 3D and MotionVector pass in this frame reuses the same hierarchy result.
		RefreshTransformWorldForDraw(world);

	}

	DrawPhase3D sys_RenderTransform::CollectActiveDrawPhases(World& world)
	{
		DrawPhase3D phases = DrawPhase3D::None;
		world.View<cmp_TerrainRenderer>(
			[&](Entity, cmp_TerrainRenderer& mr)
			{
				if (mr.enabled && mr.EnsureTerrainBuilt()) phases |= mr.drawPhase;
			});
		world.View<cmp_DeformableModelRenderer>(
			[&](Entity, cmp_DeformableModelRenderer& mr)
			{
				if (mr.enabled && mr.HasModel()) phases |= mr.drawPhase;
			});
		world.View<cmp_ModelRenderer>(
			[&](Entity, cmp_ModelRenderer& mr)
			{
				if (mr.enabled && mr.HasModel()) phases |= mr.drawPhase;
			});
		world.View<cmp_Polygon3DRenderer>(
			[&](Entity, cmp_Polygon3DRenderer& pr)
			{
				if (pr.enabled) phases |= pr.drawPhase;
			});
		// オーラはUnlitパスで描く。影だけが出るオブジェクトはビジュアルパスを1つも持たないので、
		// ここでUnlitを立てないとBaseSceneがパスごと飛ばしてしまう。
		world.View<cmp_ModelAura>(
			[&](Entity, cmp_ModelAura& aura)
			{
				if (aura.enabled) phases |= DrawPhase3D::Unlit;
			});
		return phases;
	}

	void sys_RenderTransform::ExportToEditor(World& world)
	{
		// Play中でもFreeCamera(F2)がActiveなら、エディタと同様にモデル選択を通す。
		if (!EditorViewportPickAllowed() ||
			!EditorRuntimeState::IsEditorUiFrameVisible() ||
			!EditorRuntimeState::IsEditorUiVisible())
		{
			EditorBridge::Selection::SetTransformGizmoSuppressed(false);
			return;
		}

		bool selectedTerrainEditsViewport = false;
		if (EditorBridge::Selection::HasEcs())
		{
			const Entity selected = EditorBridge::Selection::GetEcs();
			if (selected.IsValid() && world.IsAlive(selected))
			{
				if (const auto* terrain = world.Get<cmp_TerrainRenderer>(selected))
					selectedTerrainEditsViewport = terrain->enabled && terrain->editEnabled;
			}
		}
		EditorBridge::Selection::SetTransformGizmoSuppressed(selectedTerrainEditsViewport);

		const bool terrainConsumed = UpdateTerrainBrushEditor(world);
		// While a Terrain owns viewport editing, no generic world selection path may run.
		// This prevents the same left brush click from scanning every model in the scene.
		if (!selectedTerrainEditsViewport && !terrainConsumed) UpdateClickSelect3D(world);
		Draw3DPickerDebugWindow();
	}

	void sys_RenderTransform::Draw(World& world)
	{
		auto pass = world.GetCurrentDrawPass();
		auto& shader = ShaderManager::Instance().Standard();

		auto calcCameraDistance = [&](Entity e, const TransformComponent& tr) -> float
		{
			DrawMatrices draw = BuildDrawMatrices(world, e, tr);
			if (!draw.valid) return 0.0f;

			DirectX::XMFLOAT3 cameraPos{};
			if (!shader.TryGetSceneCameraPosition(cameraPos) || !RenderTransform_IsFiniteXMFLOAT3(cameraPos))
			{
				return 0.0f;
			}

			const float dx = draw.world._41 - cameraPos.x;
			const float dy = draw.world._42 - cameraPos.y;
			const float dz = draw.world._43 - cameraPos.z;
			const float distSq = dx * dx + dy * dy + dz * dz;
			return std::isfinite(distSq) ? std::sqrt(std::max(distSq, 0.0f)) : 0.0f;
		};

		// 編集可能地形。Dynamic Meshは地形コンポーネント自身が更新する。
		world.View<cmp_TerrainRenderer, TransformComponent>(
			[&](Entity e, cmp_TerrainRenderer& mr, TransformComponent& tr)
			{
				if (!mr.EnsureTerrainBuilt()) return;
				DrawRenderer(world, e, mr, tr, pass);
			});

		// 変形モデルを先に描く。シェーダー変形パラメータはこの描画の間だけ有効にする。
		world.View<cmp_DeformableModelRenderer, TransformComponent>(
			[&](Entity e, cmp_DeformableModelRenderer& mr, TransformComponent& tr)
			{
				if (!mr.enabled) return;
				if (shader.IsVelocityPass() && mr.runtimeGpuSafeMode && mr.runtimeSkipVelocityPass) return;
				mr.PrepareDistanceLodForDraw(calcCameraDistance(e, tr));
				// Draw中には分割メッシュを絶対に作らない。
				// エディタ表示・Shadow/Velocity・カメラ距離LODからGPUリソース生成が走ると固まるため、
				// 必要な分割はInspectorの明示ボタン、またはautoBuildSplitMesh許可時のUpdateだけで行う。
				const bool suppressVelocity = mr.runtimeGpuSafeMode && mr.runtimeSkipVelocityPass;
				const bool suppressDxr = mr.runtimeGpuSafeMode && mr.runtimeSuppressDxrRegistration;
				if (suppressVelocity || suppressDxr) shader.PushDrawStateOverride(suppressVelocity, suppressDxr);
				if (!ApplySphereMorphShaderParams(world, e, shader))
				{
					shader.SetMeshDeformParams(
						mr.GetMeshDeform0ForDraw(),
						mr.GetMeshDeform1(),
						mr.GetMeshDeform2(),
						mr.GetMeshDeform3(),
						mr.GetMeshDeform4(),
						mr.GetMeshDeform5(),
						mr.GetMeshDeformWindMask(),
						mr.deformTargetPart,
						mr.GetDeformTargetPartMaskForShader());
				}
				DrawRenderer(world, e, mr, tr, pass);
				shader.ClearMeshDeformParams();
				if (suppressVelocity || suppressDxr) shader.PopDrawStateOverride(suppressVelocity, suppressDxr);
			});

		shader.ClearMeshDeformParams();
		world.View<cmp_ModelRenderer, TransformComponent>(
			[&](Entity e, cmp_ModelRenderer& mr, TransformComponent& tr)
			{
				// 旧cmp_ModelRendererが残っているEntityでも二重描画しない。
				if (world.Has<cmp_DeformableModelRenderer>(e)) return;
				ApplySphereMorphShaderParams(world, e, shader);
				DrawRenderer(world, e, mr, tr, pass);
				shader.ClearMeshDeformParams();
			});
		shader.ClearMeshDeformParams();

		world.View<cmp_Polygon3DRenderer, TransformComponent>(
			[&](Entity e, cmp_Polygon3DRenderer& pr, TransformComponent& tr)
			{
				DrawPolygon3DRenderer(world, e, pr, tr, pass);
			});

		// オーラは本体を描き終えてから重ねる。Velocity / Shadow パスへは出さない。
		if (pass == Unlit && !shader.IsVelocityPass() && !shader.IsShadowPass())
		{
			DrawAllAuras(world);
		}

		if (pass == Lit || pass == Unlit || pass == Cartoon || pass == Bright)
		{
			QueueSelectedEntityOutlines(world);
		}
	}

} // namespace ECS

namespace HRGen_sys_RenderTransform
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_RenderTransform);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_RenderTransform>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_RenderTransform(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_RenderTransform, 500, &HRGen_sys_RenderTransform::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_RenderTransform, &HRGen_sys_RenderTransform::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_RenderTransform::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_RenderTransform::kTypeKey);
		host.Log(message.c_str());
	}
}
