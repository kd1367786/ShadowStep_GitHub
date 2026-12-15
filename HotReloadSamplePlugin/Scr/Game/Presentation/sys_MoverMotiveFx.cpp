#include "Pch.h"
#include "Scr/Game/Presentation/sys_MoverMotiveFx.h"

#include <unordered_set>

#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Scr/Game/Gimmick/MoverMotiveVisual.h"
#include "Scr/Game/Presentation/MoverMotiveFxShared.h"
#include "Scr/Game/Gimmick/MoverOffsetUtility.h"
#include "Scr/Game/Gimmick/MoverRiderUtility.h"
#include "Scr/Game/Gimmick/cmp_MovingWall.h"
#include "Scr/Game/Gimmick/cmp_OffsetMover.h"
#include "Scr/Game/Shared/GameUpdateLimits.h"

namespace
{
	using namespace DirectX;
	using Style = MoverMotiveVisual::Style;
	using Part = ECS::sys_MoverMotiveFx::Part;
	using PartKind = ECS::sys_MoverMotiveFx::PartKind;
	using Runtime = ECS::sys_MoverMotiveFx::Runtime;

	// モデルは Docs/ModelScripts/make_mover_motive_meshes.py で作る。
	// 歯車・送風機は回転軸 +Y・半径 1、風の筋は +Y へ長さ 1・最大幅 1。
	constexpr const char* kGearModel = "Asset/Model/MyGame/オブジェクト/動く仕掛け/MoverFx_Gear.gltf";
	constexpr const char* kFanModel = "Asset/Model/MyGame/オブジェクト/動く仕掛け/MoverFx_Fan.gltf";
	constexpr const char* kStreakModel = "Asset/Model/MyGame/オブジェクト/動く仕掛け/MoverFx_WindStreak.gltf";

	// 歯車の歯の枚数（make_mover_motive_meshes.py の GEAR_TEETH）。噛み合う小さな歯車は、歯半分だけずらして置く。
	constexpr int kGearTeeth = 16;
	constexpr float kHalfToothPhase = XM_PI / static_cast<float>(kGearTeeth);
	// 歯車モデルの寸法（半径 1 に対する割合）。歯の厚みの半分と、噛み合う2つの歯車の中心距離の係数（ピッチ円の半径）。
	constexpr float kGearHalfThickness = 0.15f;
	constexpr float kGearPitchRatio = 0.92f;
	// 本体の側面から歯車の外側の面が出る量（m）。歯車の厚みの大半は本体の中へ埋める。
	// 側面から大きく出していた時は、壁沿いを歩く Player が歯車の中を通り抜けて見えていた（歯車は見た目だけで当たりが無い）。
	constexpr float kGearFaceOut = 0.025f;
	constexpr int kStreakCount = 10;
	// 風の量が最大になる速さ（m/s）。
	constexpr float kFullWindSpeed = 1.5f;

	bool ShouldRunGameSimulationSafe()
	{
		try
		{
			return EditorRuntimeState::ShouldRunGameSimulation();
		}
		catch (...)
		{
			return false;
		}
	}

	// 早送り中は ECS の dt が伸び、巻き戻し中は 0 になる。風の筋の流れは実時間で進める。
	float RealDeltaSeconds()
	{
		float dt = 1.0f / 60.0f;
		try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
		catch (...) {}
		if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
		return (std::min)(dt, GameUpdateLimits::kMaxDeltaSeconds);
	}

	uint64_t KeyOf(ECS::Entity e)
	{
		return (static_cast<uint64_t>(e.index) << 32) | static_cast<uint64_t>(e.generation);
	}

	std::string ComparablePath(const std::string& path)
	{
		return ECS::cmp_ModelRenderer::NormalizeSlashes(ECS::cmp_ModelRenderer::MakePortableAssetPathForStore(path));
	}

	bool IsMotivePartPath(const std::string& path)
	{
		static const std::string gear = ComparablePath(kGearModel);
		static const std::string fan = ComparablePath(kFanModel);
		static const std::string streak = ComparablePath(kStreakModel);
		if (path.empty()) return false;
		const std::string p = ComparablePath(path);
		return p == gear || p == fan || p == streak;
	}

	// この System が作った部品か（番号を使い回された別の Entity を消さないよう確かめる）。
	bool IsMotivePartEntity(ECS::World& world, ECS::Entity e)
	{
		if (!e.IsValid() || !world.IsAlive(e)) return false;
		const auto* transform = world.Get<ECS::TransformComponent>(e);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(e);
		return transform && renderer && !transform->hasParent && IsMotivePartPath(renderer->path);
	}

	XMVECTOR Load3(const XMFLOAT3& v) { return XMLoadFloat3(&v); }
	XMFLOAT3 Store3(FXMVECTOR v) { XMFLOAT3 out{}; XMStoreFloat3(&out, v); return out; }

	XMVECTOR SafeNormalize(FXMVECTOR v, FXMVECTOR fallback)
	{
		const float length = XMVectorGetX(XMVector3Length(v));
		if (!std::isfinite(length) || length <= 1.0e-5f) return fallback;
		return XMVectorScale(v, 1.0f / length);
	}

	// モデルの +Y を axis へ向ける回転（右手系のまま。行ベクトルなので行が各軸の行き先）。
	XMMATRIX BasisFromY(FXMVECTOR axis)
	{
		const XMVECTOR y = SafeNormalize(axis, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
		const XMVECTOR reference = std::fabs(XMVectorGetY(y)) < 0.9f
			? XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)
			: XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
		const XMVECTOR x = SafeNormalize(XMVector3Cross(y, reference), XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
		const XMVECTOR z = XMVector3Cross(x, y);
		XMMATRIX m = XMMatrixIdentity();
		m.r[0] = XMVectorSetW(x, 0.0f);
		m.r[1] = XMVectorSetW(y, 0.0f);
		m.r[2] = XMVectorSetW(z, 0.0f);
		return m;
	}

	float NextRandom01(uint32_t& state)
	{
		state ^= state << 13;
		state ^= state >> 17;
		state ^= state << 5;
		return static_cast<float>(state & 0xFFFFFFu) / static_cast<float>(0x1000000u);
	}

	void RerollStreakLateral(Part& part, uint32_t& random)
	{
		part.lateralAngle = NextRandom01(random) * XM_2PI;
		part.lateral01 = 0.15f + 0.70f * std::sqrt(NextRandom01(random));
	}

	// ---- 重なった時の模様のちらつき（Z ファイティング）対策 ----
	//
	// 動く壁・床が別のモデル（並んだ壁など）の中を通ると、同じ平面に重なった面同士が毎フレーム前後を取り合い、
	// 模様がちらつく。描画の時だけ本体を各面から数 mm 外へ広げて、重なった面では常に動く物が手前に来るようにする。
	// cmp_ModelRenderer の見た目専用の形（m_runtimeVisualPose）を使うので、Transform・当たり判定は変わらない。
	// 動く物同士が重なった時もちらつかないよう、広げる量を本体ごとに少しずつ変える。
	// 32bit 深度・Near 0.1 では 50m 先でも約 1.5mm を見分けられるので、3〜7.5mm あれば十分で、見た目の差は分からない。
	constexpr float kOverlapNudgeBase = 0.003f;
	constexpr float kOverlapNudgeStep = 0.0015f;

	void ApplyOverlapDepthNudge(ECS::World& world, ECS::Entity entity)
	{
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		const auto* transform = world.Get<ECS::TransformComponent>(entity);
		if (!renderer || !transform) return;
		const auto data = renderer->GetModelDataShared();
		if (!data || !data->HasBounds()) return;

		const XMMATRIX worldMatrix = static_cast<XMMATRIX>(transform->world);
		const XMFLOAT3& c = data->GetBoundsCenter();
		const XMFLOAT3& e = data->GetBoundsExtents();
		const float centers[3]{ c.x, c.y, c.z };
		const float extents[3]{ e.x, e.y, e.z };
		const float nudge = kOverlapNudgeBase + kOverlapNudgeStep * static_cast<float>(entity.index % 4u);

		// 本体の向きの各軸について、原点（拡縮の中心）から一番遠い面が nudge だけ外へ出る倍率にする。
		XMMATRIX rotation = XMMatrixIdentity();
		float scale[3]{ 1.0f, 1.0f, 1.0f };
		for (int i = 0; i < 3; ++i)
		{
			const XMVECTOR axis = worldMatrix.r[i];
			const float length = XMVectorGetX(XMVector3Length(axis));
			if (!std::isfinite(length) || length <= 1.0e-6f) return;
			rotation.r[i] = XMVectorSetW(XMVectorScale(axis, 1.0f / length), 0.0f);
			const float farthest = (std::fabs(centers[i]) + (std::max)(extents[i], 0.0f)) * length;
			scale[i] = 1.0f + nudge / (std::max)(farthest, 0.05f);
		}
		// ワールドの向き → 本体の向き → 拡縮 → ワールドの向き（中心は本体の原点。描画側が原点まわりに掛ける）。
		const XMMATRIX pose = XMMatrixTranspose(rotation) * XMMatrixScaling(scale[0], scale[1], scale[2]) * rotation;
		const Math::Matrix stored = pose;
		renderer->m_runtimeVisualPose = stored;
		renderer->m_runtimeVisualPrevPose = stored;  // 毎フレーム同じなので、動きのブレ（Velocity）は出さない
		renderer->m_runtimeVisualPoseActive = true;
	}

	void ClearOverlapDepthNudge(ECS::World& world, ECS::Entity entity)
	{
		if (auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity))
		{
			renderer->m_runtimeVisualPoseActive = false;
			renderer->m_runtimeVisualPose = Math::Matrix::Identity;
			renderer->m_runtimeVisualPrevPose = Math::Matrix::Identity;
		}
	}

	// 1つの本体について、毎フレーム必要な値。View の中で写しておき、View の外で部品を作る・動かす。
	struct OwnerInfo
	{
		ECS::Entity entity{};
		int style = 0;
		float scale = 1.0f;
		bool initialized = false;  // 本体の System が開始位置を記録済みか
		XMFLOAT3 startWorld{ 0.0f, 0.0f, 0.0f };   // Play開始時の位置（ワールド）。未記録なら今の位置
		XMFLOAT3 worldOffset{ 0.0f, 0.0f, 0.0f };  // 開始位置 → 移動先（ワールド）
	};

	template<class MoverT>
	OwnerInfo MakeOwnerInfo(ECS::World& world, ECS::Entity entity, const MoverT& mover, const ECS::TransformComponent& transform)
	{
		OwnerInfo info{};
		info.entity = entity;
		info.style = MoverMotiveVisual::SanitizeStyle(mover.m_motiveVisual);
		info.scale = MoverMotiveVisual::SanitizeScale(mover.m_motiveVisualScale);
		info.initialized = mover.m_runtimeInitialized;
		const XMMATRIX parentWorld = static_cast<XMMATRIX>(MoverOffsetUtility::ResolveParentWorld(world, transform));
		// ステージ開始演出の間はゲームが止まっていて、本体の System がまだ開始位置を記録していない。
		// その間もまだ一度も動いていないので、今のローカル位置を開始位置として部品を先に出しておく
		// （本体の System も、動き始める時に同じ値を開始位置として記録する）。
		const XMFLOAT3 startLocal = info.initialized
			? mover.m_runtimeStartPosition
			: XMFLOAT3(transform.transform.position.x, transform.transform.position.y, transform.transform.position.z);
		info.startWorld = Store3(XMVector3TransformCoord(Load3(startLocal), parentWorld));
		info.worldOffset = MoverOffsetUtility::OffsetToWorld(mover.m_moveOffset, mover.m_offsetUsesRotation, transform);
		return info;
	}

	// ---- 部品の並べ方 ----

	// 横に動く物: 両側面の下に車輪のような歯車。転がる向き・量は移動量そのまま（転がり = 移動量 / 半径）。
	// 上に小さな歯車を噛み合わせ、逆向きに回して「歯車仕掛けで進んでいる」ことを見せる。
	void LayoutRollingGears(const MoverRider::MoverBox& box, const Runtime& rt, float scale, std::vector<Part>& out)
	{
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const XMVECTOR d = Load3(rt.direction);
		const XMVECTOR dh = SafeNormalize(XMVectorSetY(d, 0.0f), XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f));
		// 転がる回転軸。この軸まわりに正に回すと、上の歯が進む向きへ動く。
		const XMVECTOR a = SafeNormalize(XMVector3Cross(up, dh), XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
		const float halfA = MoverRider::BoxExtentAlong(box, a);
		const float halfD = MoverRider::BoxExtentAlong(box, dh);
		const float halfY = MoverRider::BoxExtentAlong(box, up);
		const float r = std::clamp((std::min)(halfY, halfD) * 0.42f, 0.25f, 0.85f) * scale;

		// 本体の位置からの相対。本体と一緒に動く。
		const XMVECTOR boxRel = XMVectorSubtract(Load3(rt.startBoxCenter), Load3(rt.startTranslation));
		const XMVECTOR baseRel = XMVectorSubtract(boxRel, XMVectorScale(up, halfY - r));
		std::vector<float> alongs;
		if (halfD > 2.4f * r) alongs = { -(halfD - 1.05f * r), halfD - 1.05f * r };
		else alongs = { 0.0f };

		const float smallR = r * 0.55f;
		for (const float along : alongs)
		{
			for (const float side : { -1.0f, 1.0f })
			{
				Part wheel{};
				wheel.kind = PartKind::Gear;
				wheel.attached = true;
				wheel.center = Store3(XMVectorAdd(XMVectorAdd(baseRel, XMVectorScale(dh, along)),
					XMVectorScale(a, side * (halfA - kGearHalfThickness * r + kGearFaceOut))));
				wheel.axis = Store3(a);
				wheel.radius = r;
				wheel.spinPerMeter = 1.0f / r;
				out.push_back(wheel);

				// 噛み合う小さな歯車。本体の内側寄り・斜め上に置く（上端からはみ出すなら付けない）。
				const XMVECTOR inward = (along > 0.0f) ? XMVectorNegate(dh) : dh;
				const float tilt = XMConvertToRadians(40.0f);
				const XMVECTOR dir2 = SafeNormalize(XMVectorAdd(XMVectorScale(up, std::cos(tilt)), XMVectorScale(inward, std::sin(tilt))), up);
				const XMVECTOR c2 = XMVectorAdd(Load3(wheel.center), XMVectorScale(dir2, (r + smallR) * kGearPitchRatio));
				if (XMVectorGetY(XMVectorSubtract(c2, boxRel)) > halfY - smallR) continue;
				Part pinion = wheel;
				pinion.center = Store3(c2);
				pinion.radius = smallR;
				pinion.spinPerMeter = -1.0f / smallR;
				pinion.phase = kHalfToothPhase;
				out.push_back(pinion);
			}
		}
	}

	// 縦に動く扉・壁・床: 本体の前後の面に歯車を付け、本体と一緒に上下させる（attached）。
	// 以前はワールドに固定していたため、本体が上下しても歯車が開始位置に取り残されていた。
	// 移動量に合わせて回り、左右の歯車は互いに逆へ回る（見えないラックを登り降りする形）。
	// 歯車は本体の「後ろ側の端」（上がる物は下端、下がる物は上端）に付け、地面に沈む扉でも最後まで見えるようにする。
	void LayoutRackGears(const MoverRider::MoverBox& box, const Runtime& rt, float scale, std::vector<Part>& out)
	{
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const XMVECTOR d = Load3(rt.direction);
		// 上がる物は下端（-1）、下がる物は上端（+1）。
		const float endSign = (XMVectorGetY(d) > 0.0f) ? -1.0f : 1.0f;

		// 扉の幅の向き: 水平に近い箱の軸のうち、長い方。
		int widthAxis = -1;
		for (int i = 0; i < 3; ++i)
		{
			if (std::fabs(box.axis[i].y) >= 0.7f) continue;
			if (widthAxis < 0 || box.half[i] > box.half[widthAxis]) widthAxis = i;
		}
		const XMVECTOR w = (widthAxis >= 0)
			? SafeNormalize(XMVectorSetY(Load3(box.axis[widthAxis]), 0.0f), XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f))
			: XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
		const XMVECTOR n = SafeNormalize(XMVector3Cross(w, up), XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f));
		const float halfW = MoverRider::BoxExtentAlong(box, w);
		const float halfN = MoverRider::BoxExtentAlong(box, n);
		const float halfY = MoverRider::BoxExtentAlong(box, up);
		float r = std::clamp((std::min)(halfY * 0.22f, halfW * 0.45f), 0.25f, 0.8f) * scale;
		// 薄い床でも歯車が上下の面からはみ出さないようにする。
		if (halfY > 0.0f) r = (std::min)(r, (std::max)(halfY * 0.9f, 0.05f));
		// 歯の当たる所の動く向き（n × w）と移動の向きが同じなら +1。
		const float k = XMVectorGetX(XMVector3Dot(XMVector3Cross(n, w), d));

		// 本体の位置からの相対。本体と一緒に動く。
		const XMVECTOR boxRel = XMVectorSubtract(Load3(rt.startBoxCenter), Load3(rt.startTranslation));
		const XMVECTOR base = XMVectorAdd(boxRel, XMVectorScale(up, endSign * (std::max)(halfY - r - 0.05f, 0.0f)));
		const float edge = halfW - 1.1f * r;
		std::vector<float> sides;
		if (edge > 0.2f) sides = { -1.0f, 1.0f };
		else sides = { 0.0f };

		const float smallR = r * 0.55f;
		for (const float face : { -1.0f, 1.0f })
		{
			for (const float side : sides)
			{
				Part gear{};
				gear.kind = PartKind::Gear;
				gear.attached = true;
				gear.center = Store3(XMVectorAdd(XMVectorAdd(base, XMVectorScale(w, side * (std::max)(edge, 0.0f))),
					XMVectorScale(n, face * (halfN - kGearHalfThickness * r + kGearFaceOut))));
				gear.axis = Store3(n);
				gear.radius = r;
				gear.spinPerMeter = ((side == 0.0f) ? -1.0f : -side) * k / r;
				out.push_back(gear);

				// 内側・本体の中央寄り（斜め）に小さな歯車を噛み合わせる。本体からはみ出すなら付けない。
				const float inwardSign = (side == 0.0f) ? 1.0f : -side;
				const float tilt = XMConvertToRadians(35.0f);
				const XMVECTOR dir2 = SafeNormalize(XMVectorAdd(XMVectorScale(up, -endSign * std::cos(tilt)),
					XMVectorScale(w, inwardSign * std::sin(tilt))), up);
				const XMVECTOR c2 = XMVectorAdd(Load3(gear.center), XMVectorScale(dir2, (r + smallR) * kGearPitchRatio));
				if (std::fabs(XMVectorGetY(XMVectorSubtract(c2, boxRel))) > halfY - smallR) continue;
				Part pinion = gear;
				pinion.center = Store3(c2);
				pinion.radius = smallR;
				pinion.spinPerMeter = -gear.spinPerMeter * r / smallR;
				pinion.phase = kHalfToothPhase;
				out.push_back(pinion);
			}
		}
	}

	// 風: 通り道の端に送風機を置く。縦に動く床は一番下の位置の真下、横に動く物は開始位置の後ろ。
	// 羽根は移動量に合わせて回り、風の筋は送風機と本体の間を、動いている向きへ流れる。
	void LayoutWind(const MoverRider::MoverBox& box, Runtime& rt, float scale, bool vertical, float distance, std::vector<Part>& out)
	{
		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const XMVECTOR d = Load3(rt.direction);
		const XMVECTOR startCenter = Load3(rt.startBoxCenter);
		const float halfY = MoverRider::BoxExtentAlong(box, up);

		XMVECTOR flow{};
		XMVECTOR fanCenter{};
		float extent = 0.0f;
		float fanR = 1.0f;
		if (vertical)
		{
			const float halfX = MoverRider::BoxExtentAlong(box, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
			const float halfZ = MoverRider::BoxExtentAlong(box, XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f));
			fanR = std::clamp((std::min)(halfX, halfZ) * 0.85f, 0.3f, 1.6f) * scale;
			flow = up;
			extent = halfY;
			// 一番低い位置（上がる床は開始位置、下がる床は移動先）の真下。
			const XMVECTOR lowCenter = (XMVectorGetY(d) > 0.0f) ? startCenter : XMVectorAdd(startCenter, XMVectorScale(d, distance));
			fanCenter = XMVectorSubtract(lowCenter, XMVectorScale(up, halfY + 0.12f * fanR + 0.06f));
		}
		else
		{
			const XMVECTOR dh = SafeNormalize(XMVectorSetY(d, 0.0f), XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f));
			const XMVECTOR a = SafeNormalize(XMVector3Cross(up, dh), XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
			fanR = std::clamp((std::min)(halfY, MoverRider::BoxExtentAlong(box, a)) * 0.8f, 0.3f, 1.6f) * scale;
			flow = d;
			extent = MoverRider::BoxExtentAlong(box, d);
			fanCenter = XMVectorSubtract(startCenter, XMVectorScale(d, extent + 0.12f * fanR + 0.35f));
		}

		rt.fanCenter = Store3(fanCenter);
		rt.flowAxis = Store3(flow);
		rt.fanRadius = fanR;
		rt.moverExtentAlongFlow = extent;

		Part fan{};
		fan.kind = PartKind::Fan;
		fan.attached = false;
		fan.center = rt.fanCenter;
		fan.axis = rt.flowAxis;
		fan.radius = fanR;
		// 本体が送風機から離れる向きに動く時、羽根は正に回る（向きを変えると逆に回る）。
		fan.spinPerMeter = 2.4f / fanR * XMVectorGetX(XMVector3Dot(d, flow));
		out.push_back(fan);

		for (int i = 0; i < kStreakCount; ++i)
		{
			Part streak{};
			streak.kind = PartKind::Streak;
			streak.attached = false;
			streak.center = rt.fanCenter;
			streak.axis = rt.flowAxis;
			streak.radius = fanR;
			streak.u = (static_cast<float>(i) + 0.5f) / static_cast<float>(kStreakCount);
			RerollStreakLateral(streak, rt.random);
			out.push_back(streak);
		}
	}

	ECS::Entity CreatePartEntity(ECS::World& world, const char* modelPath, DrawPhase3D phase, bool receiveShadow)
	{
		const ECS::Entity entity = world.Create();
		{
			auto* transform = world.Emplace<ECS::TransformComponent>(entity);
			if (!transform)
			{
				world.Destroy(entity);
				return {};
			}
			transform->hasParent = false;
			transform->dirty = true;
		}
		// Emplace<cmp_ModelRenderer> で配列が動くので、上の transform はここから先で使わない。
		auto* model = world.Emplace<ECS::cmp_ModelRenderer>(entity);
		if (!model)
		{
			world.Destroy(entity);
			return {};
		}
		model->drawPhase = phase;
		model->receiveShadow = receiveShadow;
		if (!model->LoadModelFromPath(modelPath))
		{
			world.Destroy(entity);
			return {};
		}
		model->enabled = false;
		return entity;
	}

	bool WritePart(ECS::World& world, ECS::Entity entity, FXMMATRIX matrix, bool visible)
	{
		auto* transform = world.Get<ECS::TransformComponent>(entity);
		auto* renderer = world.Get<ECS::cmp_ModelRenderer>(entity);
		if (!transform || !renderer) return false;
		const bool wasVisible = renderer->enabled;
		renderer->enabled = visible;
		if (!visible) return true;
		const Math::Matrix m = matrix;
		transform->transform.SetLocalMatrix(m);
		// world は直接書かない（local だけ書く）。この System は PreUpdate で、
		// TransformHierarchySystem（Update）が「prevWorld = world → world = local」と進める前に走る。
		// ここで world まで書くと prevWorld も同じ値になり、歯車の回転・移動のモーションベクトルが常に 0 になって、
		// FSR / TAA が歯車を静止物として扱い、回る歯がぼやけたり残像が出たりしていた。
		// 表示に切り替わった最初のフレームだけは world も書き、古い（非表示の間の）位置からの大きな速度を出さない。
		if (!wasVisible || !transform->hasPrevWorld) transform->world = m;
		transform->dirty = true;
		return true;
	}

	// 部品を作り、並べ方を決める。本体のモデルがまだ読めていなければ false（次のフレームでやり直す）。
	bool BuildRuntime(ECS::World& world, const OwnerInfo& info, Runtime& rt)
	{
		rt.parts.clear();
		rt.style = static_cast<int>(Style::None);
		rt.hasLastTravel = false;
		rt.intensity = 0.0f;

		const Math::Matrix ownerWorld = ECS::EntityTransformUtility::BuildFreshWorld(world, info.entity);
		MoverRider::MoverBox box{};
		if (!MoverRider::BuildMoverBox(world, info.entity, ownerWorld, 0.0f, box)) return false;

		const XMVECTOR offset = Load3(info.worldOffset);
		const float distance = XMVectorGetX(XMVector3Length(offset));
		rt.startTranslation = info.startWorld;
		// 動かない物には何も付けない。
		if (!std::isfinite(distance) || distance <= 1.0e-3f) return true;

		const XMVECTOR d = XMVectorScale(offset, 1.0f / distance);
		rt.direction = Store3(d);
		// 箱の中心は本体の位置と一緒に平行移動するだけなので、今の箱から開始時の箱を出せる。
		const Math::Vector3 nowTranslation = ownerWorld.Translation();
		const XMVECTOR moved = XMVectorSubtract(XMVectorSet(nowTranslation.x, nowTranslation.y, nowTranslation.z, 0.0f), Load3(info.startWorld));
		rt.startBoxCenter = Store3(XMVectorSubtract(Load3(box.center), moved));

		const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
		const float halfX = MoverRider::BoxExtentAlong(box, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
		const float halfZ = MoverRider::BoxExtentAlong(box, XMVectorSet(0.0f, 0.0f, 1.0f, 0.0f));
		const float halfY = MoverRider::BoxExtentAlong(box, up);
		const bool vertical = std::fabs(XMVectorGetY(d)) >= 0.7f;
		const bool thinPlatform = halfY < (std::max)(halfX, halfZ) * 0.6f;

		Style style = static_cast<Style>(info.style);
		if (style == Style::Auto) style = (vertical && thinPlatform) ? Style::Wind : Style::Gear;
		if (style == Style::None) return true;

		std::vector<Part> parts;
		if (style == Style::Wind)
		{
			LayoutWind(box, rt, info.scale, vertical, distance, parts);
		}
		else if (vertical)
		{
			LayoutRackGears(box, rt, info.scale, parts);
		}
		else
		{
			LayoutRollingGears(box, rt, info.scale, parts);
		}

		// 描き方は本体に合わせる。影は落とさない（日向スイッチの判定を部品の影で変えないため）。
		DrawPhase3D phase = DrawPhase3D::Lit;
		bool receiveShadow = true;
		if (const auto* ownerRenderer = world.Get<ECS::cmp_ModelRenderer>(info.entity))
		{
			phase = static_cast<DrawPhase3D>(static_cast<std::uint32_t>(ownerRenderer->drawPhase) &
				~static_cast<std::uint32_t>(DrawPhase3D::Shadow));
			if (phase == DrawPhase3D::None) phase = DrawPhase3D::Lit;
			receiveShadow = ownerRenderer->receiveShadow;
		}
		// ここから下で Entity を作る。上の ownerRenderer のような部品への参照は使わない。

		for (Part& part : parts)
		{
			const char* path = (part.kind == PartKind::Gear) ? kGearModel
				: (part.kind == PartKind::Fan) ? kFanModel : kStreakModel;
			// 風の筋は光る線なので、本体の描き方（漫画調など）に合わせず通常の Lit で描く。
			part.entity = CreatePartEntity(world, path, part.kind == PartKind::Streak ? DrawPhase3D::Lit : phase, receiveShadow);
			if (part.entity.IsValid()) rt.parts.push_back(part);
		}
		rt.style = static_cast<int>(style);
		return true;
	}

	// 毎フレーム、本体の実際の位置から部品を動かす。
	void UpdateRuntime(ECS::World& world, const OwnerInfo& info, Runtime& rt, float realDt)
	{
		if (rt.parts.empty()) return;

		const Math::Vector3 t = ECS::EntityTransformUtility::BuildFreshWorld(world, info.entity).Translation();
		const XMVECTOR translation = XMVectorSet(t.x, t.y, t.z, 0.0f);
		const XMVECTOR moved = XMVectorSubtract(translation, Load3(rt.startTranslation));
		const XMVECTOR d = Load3(rt.direction);
		// 開始位置から移動の向きへ進んだ量（m）。部品の回転角はこれだけで決まるので、巻き戻せば逆に回る。
		float travel = XMVectorGetX(XMVector3Dot(moved, d));
		if (!std::isfinite(travel)) travel = 0.0f;
		if (!rt.hasLastTravel)
		{
			rt.lastTravel = travel;
			rt.hasLastTravel = true;
		}
		const float frameTravel = travel - rt.lastTravel;
		rt.lastTravel = travel;
		float speed = (realDt > 1.0e-5f) ? frameTravel / realDt : 0.0f;
		if (!std::isfinite(speed)) speed = 0.0f;
		speed = std::clamp(speed, -50.0f, 50.0f);

		// 本体が隠れている間は部品も隠す。
		const auto* ownerRenderer = world.Get<ECS::cmp_ModelRenderer>(info.entity);
		const bool ownerVisible = ownerRenderer && ownerRenderer->enabled;

		// 風の量。速いほど強く、止まると少しずつ弱まって消える。
		const XMVECTOR flow = Load3(rt.flowAxis);
		float gap = 0.0f;
		if (rt.style == static_cast<int>(Style::Wind))
		{
			const float target = std::clamp(std::fabs(speed) / kFullWindSpeed, 0.0f, 1.0f);
			const float rate = target > rt.intensity ? 10.0f : 3.0f;
			rt.intensity += (target - rt.intensity) * (1.0f - std::exp(-realDt * rate));
			if (std::fabs(speed) > 0.02f)
				rt.flowSign = (speed * XMVectorGetX(XMVector3Dot(d, flow)) >= 0.0f) ? 1.0f : -1.0f;
			// 送風機から本体の手前の面までの距離。風の筋はこの間を流れる。
			const XMVECTOR boxNow = XMVectorAdd(Load3(rt.startBoxCenter), moved);
			gap = XMVectorGetX(XMVector3Dot(XMVectorSubtract(boxNow, Load3(rt.fanCenter)), flow)) - rt.moverExtentAlongFlow;
			gap = (std::max)(std::isfinite(gap) ? gap : 0.0f, 0.0f);
		}
		if (rt.style == static_cast<int>(Style::Wind))
		{
			// エフェクト（sys_GimmickFx）へ送風機の様子を渡す。風の帯・巻き上がる光に使う。
			MoverMotiveFxShared::Wind w{};
			w.fanCenter = rt.fanCenter;
			w.flowAxis = rt.flowAxis;
			w.fanRadius = rt.fanRadius;
			w.gap = gap;
			w.intensity = rt.intensity;
			w.flowSign = rt.flowSign;
			w.visible = ownerVisible;
			w.owner = KeyOf(info.entity);
			MoverMotiveFxShared::Current().winds.push_back(w);
		}
		const XMMATRIX flowBasis = BasisFromY(flow);
		const XMVECTOR lateralX = flowBasis.r[0];
		const XMVECTOR lateralZ = flowBasis.r[2];
		const float streakSpeed = 2.0f + std::fabs(speed) * 3.0f;

		for (Part& part : rt.parts)
		{
			if (part.kind == PartKind::Streak)
			{
				part.u += rt.flowSign * realDt * streakSpeed / (std::max)(gap, 0.6f);
				if (part.u >= 1.0f || part.u < 0.0f)
				{
					part.u -= std::floor(part.u);
					RerollStreakLateral(part, rt.random);
				}
				// 両端では短くして、送風機から湧いて本体に当たって消えるように見せる。
				const float envelope = std::sin(part.u * XM_PI);
				const float length = (std::min)(0.35f + 0.9f * rt.intensity, gap * 0.6f + 0.05f) * envelope;
				const bool visible = ownerVisible && rt.intensity > 0.04f && gap > 0.3f && length > 0.03f;
				if (!visible)
				{
					WritePart(world, part.entity, XMMatrixIdentity(), false);
					continue;
				}
				const float lateral = part.lateral01 * rt.fanRadius * 0.85f;
				const XMVECTOR position = XMVectorAdd(XMVectorAdd(Load3(rt.fanCenter), XMVectorScale(flow, part.u * gap)),
					XMVectorAdd(XMVectorScale(lateralX, std::cos(part.lateralAngle) * lateral),
						XMVectorScale(lateralZ, std::sin(part.lateralAngle) * lateral)));
				const XMVECTOR streakDir = XMVectorScale(flow, rt.flowSign);
				const XMVECTOR tail = XMVectorSubtract(position, XMVectorScale(streakDir, length * 0.5f));
				const float width = (0.05f + 0.03f * rt.intensity) * (std::max)(rt.fanRadius, 0.5f);
				const XMMATRIX m = XMMatrixScaling(width, length, width) * BasisFromY(streakDir) *
					XMMatrixTranslationFromVector(XMVectorSetW(tail, 1.0f));
				WritePart(world, part.entity, m, true);
				continue;
			}

			const float angle = travel * part.spinPerMeter + part.phase;
			const XMVECTOR center = part.attached ? XMVectorAdd(translation, Load3(part.center)) : Load3(part.center);
			const XMMATRIX m = XMMatrixScaling(part.radius, part.radius, part.radius) * XMMatrixRotationY(angle) *
				BasisFromY(Load3(part.axis)) * XMMatrixTranslationFromVector(XMVectorSetW(center, 1.0f));
			WritePart(world, part.entity, m, ownerVisible);

			if (part.kind == PartKind::Gear)
			{
				// エフェクト（sys_GimmickFx）へ歯車の様子を渡す。回転の光跡・噛み合わせの火花に使う。
				MoverMotiveFxShared::Gear g{};
				g.center = Store3(center);
				g.axis = Store3(SafeNormalize(Load3(part.axis), XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f)));
				g.radius = part.radius;
				g.angle = angle;
				g.angularSpeed = speed * part.spinPerMeter;
				g.pinion = std::fabs(part.phase) > 1.0e-5f;
				g.visible = ownerVisible;
				g.owner = KeyOf(info.entity);
				MoverMotiveFxShared::Current().gears.push_back(g);
			}
		}
	}
}

void ECS::sys_MoverMotiveFx::PreUpdate(World& world, float /*dt*/)
{
	if (!ShouldRunGameSimulationSafe())
	{
		MoverMotiveFxShared::Invalidate();
		return;
	}
	// F3 の一時停止・時間だけ進める確認中は、そのまま止める（エフェクトへ渡す様子も前のまま残す）。
	if (GamePauseState::IsEditorPlayPaused() || GamePauseState::IsEditorTimeOnly()) return;
	MoverMotiveFxShared::Begin();
	// ステージ開始演出・リトライの幕・Esc のメニューは StopPaused でゲームを止める。
	// この間も部品は作って表示する（最初から見えるように）。風の筋などの流れは止めておく。
	const bool stopPaused = GamePauseState::IsStopPaused();

	if (!m_leftoverChecked)
	{
		DestroyLeftoverParts(world);
		m_leftoverChecked = true;
	}

	const float realDt = stopPaused ? 0.0f : RealDeltaSeconds();

	// 本体の情報を写す。View の中では Entity を作らない（走査中の配列が動くため）。
	// ViewAll を使う。ステージ開始演出・リトライの幕は RuntimeStopAllGameUpdates で全 Entity の更新を止めるので、
	// View では本体が1つも見えず、「本体が消えた」と判断して部品を全部消していた（開始演出で歯車が出なかった原因）。
	// ここは見た目だけの処理なので、更新停止に関係なく本体を拾う（動きは本体の位置に従うだけなので、止まっていれば止まる）。
	std::vector<OwnerInfo> owners;
	world.ViewAll<cmp_MovingWall, TransformComponent>([&](Entity entity, cmp_MovingWall& wall, TransformComponent& transform)
	{
		owners.push_back(MakeOwnerInfo(world, entity, wall, transform));
	});
	world.ViewAll<cmp_OffsetMover, TransformComponent>([&](Entity entity, cmp_OffsetMover& mover, TransformComponent& transform)
	{
		owners.push_back(MakeOwnerInfo(world, entity, mover, transform));
	});

	// 本体が消えた（シーンの読み直し・削除）控えを片付ける。
	std::unordered_set<uint64_t> alive;
	alive.reserve(owners.size());
	for (const OwnerInfo& info : owners) alive.insert(KeyOf(info.entity));
	for (auto it = m_runtime.begin(); it != m_runtime.end();)
	{
		if (alive.count(it->first) != 0)
		{
			++it;
			continue;
		}
		DestroyRuntimeParts(world, it->second);
		it = m_runtime.erase(it);
	}

	for (const OwnerInfo& info : owners)
	{
		ApplyOverlapDepthNudge(world, info.entity);
	}
	m_overlapNudgeApplied = !owners.empty();

	for (const OwnerInfo& info : owners)
	{
		// unordered_map の要素への参照は、他の要素を足しても動かない。
		Runtime& rt = m_runtime[KeyOf(info.entity)];
		if (rt.owner != info.entity)
		{
			DestroyRuntimeParts(world, rt);
			rt = Runtime{};
			rt.owner = info.entity;
			rt.random ^= info.entity.index * 2654435761u + 1u;
		}

		// Inspector で演出・大きさを変えたら作り直す。
		if (rt.built && (rt.requestedStyle != info.style || std::fabs(rt.requestedScale - info.scale) > 1.0e-4f))
		{
			DestroyRuntimeParts(world, rt);
			rt.built = false;
		}
		rt.requestedStyle = info.style;
		rt.requestedScale = info.scale;

		// 仮の開始位置（開始演出中の今の位置）で作った後、本体の System が記録した開始位置と
		// ずれていたら（読み込み直しで位置が戻された等）、正しい開始位置で作り直す。
		if (rt.built && rt.provisionalStart && info.initialized)
		{
			const float drift = XMVectorGetX(XMVector3Length(XMVectorSubtract(Load3(rt.startTranslation), Load3(info.startWorld))));
			if (!std::isfinite(drift) || drift > 1.0e-3f)
			{
				DestroyRuntimeParts(world, rt);
				rt.built = false;
			}
			else
			{
				rt.provisionalStart = false;
			}
		}

		if (!rt.built)
		{
			rt.built = BuildRuntime(world, info, rt);
			rt.provisionalStart = rt.built && !info.initialized;
		}
		if (rt.built) UpdateRuntime(world, info, rt, realDt);
	}
}

void ECS::sys_MoverMotiveFx::EditorPreview(World& world, float /*dt*/)
{
	if (ShouldRunGameSimulationSafe()) return;
	MoverMotiveFxShared::Invalidate();

	// Play を止めたら部品を全部消す。
	for (auto& [key, rt] : m_runtime) DestroyRuntimeParts(world, rt);
	m_runtime.clear();
	// 重なり対策で広げた見た目を元に戻す（Edit 中は広げない）。
	if (m_overlapNudgeApplied)
	{
		world.ViewAll<cmp_MovingWall>([&](Entity entity, cmp_MovingWall&) { ClearOverlapDepthNudge(world, entity); });
		world.ViewAll<cmp_OffsetMover>([&](Entity entity, cmp_OffsetMover&) { ClearOverlapDepthNudge(world, entity); });
		m_overlapNudgeApplied = false;
	}
	if (!m_leftoverChecked)
	{
		DestroyLeftoverParts(world);
		m_leftoverChecked = true;
	}
}

void ECS::sys_MoverMotiveFx::DestroyRuntimeParts(World& world, Runtime& rt)
{
	for (const Part& part : rt.parts)
	{
		if (IsMotivePartEntity(world, part.entity)) world.Destroy(part.entity);
	}
	rt.parts.clear();
}

void ECS::sys_MoverMotiveFx::DestroyLeftoverParts(World& world)
{
	std::vector<Entity> leftovers;
	world.ViewAll<TransformComponent, cmp_ModelRenderer>([&](Entity e, TransformComponent& transform, cmp_ModelRenderer& model)
	{
		if (!transform.hasParent && IsMotivePartPath(model.path)) leftovers.push_back(e);
	});
	for (const Entity e : leftovers) world.Destroy(e);
}

namespace HRGen_sys_MoverMotiveFx
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_MoverMotiveFx);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_MoverMotiveFx>();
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

void Register_sys_MoverMotiveFx(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		// sys_MovingWall(900) / sys_OffsetMover(902) が位置を決めた後、sys_Player(1000) の前。
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
			host, "Default", sys_MoverMotiveFx, 905, &HRGen_sys_MoverMotiveFx::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_MoverMotiveFx, &HRGen_sys_MoverMotiveFx::Cmd_Rebuild);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_MoverMotiveFx::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_MoverMotiveFx::kTypeKey);
		host.Log(message.c_str());
	}
}
