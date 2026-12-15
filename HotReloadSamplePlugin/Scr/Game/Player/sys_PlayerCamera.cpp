#include "Pch.h"
#include "sys_PlayerCamera.h"

#include "Scr/Game/Player/cmp_PlayerCamera.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Game/Player/PlayerCameraFollow.h"
#include "Scr/Common/Camera/CameraCollisionUtility.h"
#include "Scr/Common/Camera/TpsCamera/sys_TpsCamera.h"
#include "Framework/Runtime/RuntimeSeeThrough.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Debug/CpuScopeProfiler.h"

namespace
{
	// プレイヤーが壁の裏などに隠れたら、手前の物をプレイヤーの周りだけ透かす。
	//
	// カメラからプレイヤーの足元・胴・頭へレイを飛ばし、胴が遮られているか、
	// 3本のうち2本以上が遮られていれば「隠れている」とする。
	// 物理レイと、描画側がメッシュの三角形へ飛ばすレイのどちらかで遮られていれば隠れている。
	//
	// 透けている間も壁のコライダーはそのままなので、レイは当たり続け、ちらつかない。
	// 見えてから少し待って（猶予）戻し始めるので、境目を行き来しても点滅しない。
	void UpdateSeeThrough(ECS::World& world, cmp_PlayerCamera& camera)
	{
		float dt = static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds());
		if (!std::isfinite(dt) || dt <= 0.0f || dt > 0.10f) dt = 1.0f / 60.0f;

		ECS::Entity playerEntity{};
		Math::Vector3 feet{};
		bool found = false;
		world.View<cmp_Player, ECS::TransformComponent>(
			[&](ECS::Entity e, cmp_Player&, ECS::TransformComponent& transform)
			{
				if (found) return;
				feet = Math::Vector3(transform.world._41, transform.world._42, transform.world._43);
				playerEntity = e;
				found = true;
			});

		if (!camera.m_seeThroughEnabled || !camera.m_runtimeCameraValid || !found ||
			!CameraCollisionUtility::IsFiniteVector(feet))
		{
			camera.m_runtimeSeeThroughStrength = 0.0f;
			camera.m_runtimeSeeThroughHold = 0.0f;
			camera.m_runtimeSeeThroughOccluded = false;
			return;
		}

		const Math::Vector3 eye = camera.m_runtimeCameraPosition;
		void* ignored = CameraCollisionUtility::ResolveIgnoredColliderUser(world, playerEntity);
		// カメラの衝突マスクより広く取る。カメラが押し戻されない物（動く壁など）の裏に入った時こそ
		// プレイヤーが隠れるので、形を持つ物は全部対象にし、キャラクターやアイテム・判定用の体積だけ外す。
		const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
		const uint32_t typeMask = static_cast<uint32_t>(Physics::CollisionType::All) & ~(
			static_cast<uint32_t>(Physics::CollisionType::Player) |
			static_cast<uint32_t>(Physics::CollisionType::Enemy) |
			static_cast<uint32_t>(Physics::CollisionType::NPC) |
			static_cast<uint32_t>(Physics::CollisionType::Item) |
			static_cast<uint32_t>(Physics::CollisionType::Sensor) |
			static_cast<uint32_t>(Physics::CollisionType::Event) |
			static_cast<uint32_t>(Physics::CollisionType::Damage) |
			static_cast<uint32_t>(Physics::CollisionType::DamageLine));

		// 足元・胴・頭。プレイヤーの Transform は足元が原点。
		static constexpr float kProbeHeights[3] = { 0.35f, 0.9f, 1.5f };
		bool blocked[3] = { false, false, false };
		int blockedCount = 0;
		for (int i = 0; i < 3; ++i)
		{
			const Math::Vector3 point = feet + Math::Vector3(0.0f, kProbeHeights[i], 0.0f);
			Physics::RaycastHit hit{};
			if (!CameraCollisionUtility::RaycastSegment(eye, point, ignored, mask, typeMask, hit)) continue;
			// プレイヤーのすぐ手前で止まる上向きの面は、プレイヤーが立っている床なので数えない。
			// 壁（横向きの面）はプレイヤーに接していても数える。壁に背を付けた時こそ隠れやすい。
			const float remain = (eye - point).Length() * (1.0f - std::clamp(hit.fraction, 0.0f, 1.0f));
			if (remain < 0.25f && hit.normal.y > 0.6f) continue;
			blocked[i] = true;
			++blockedCount;
		}
		// 撮影・確認用。PROJECT1_SEE_THROUGH_FORCE=1 の間は常に「隠れている」扱いにする。
		static const bool s_forceOccluded = []()
		{
			char buf[8]{};
			return ::GetEnvironmentVariableA("PROJECT1_SEE_THROUGH_FORCE", buf, static_cast<DWORD>(sizeof(buf))) > 0 && buf[0] == '1';
		}();
		// 物理レイに加えて、描画側（StandardShader）が見えている形でレイを飛ばした結果も見る。
		// コライダーを持たない物や、コライダーが見た目とずれている物の裏に入った時はこちらで拾う。
		const bool occluded = s_forceOccluded || blocked[1] || blockedCount >= 2 ||
			RuntimeSeeThrough::WasRenderOccluded();
		camera.m_runtimeSeeThroughOccluded = occluded;
		// 自動計測（PROJECT1_BENCH_PROBE=SeeThrough/）用。
		Debug::CpuScopeProfiler::Record("SeeThrough/blocked rays", static_cast<double>(blockedCount));

		if (occluded) camera.m_runtimeSeeThroughHold = (std::max)(camera.m_seeThroughHoldSeconds, 0.0f);
		else camera.m_runtimeSeeThroughHold = (std::max)(camera.m_runtimeSeeThroughHold - dt, 0.0f);

		const bool wantVisible = occluded || camera.m_runtimeSeeThroughHold > 0.0f;
		const float speed = wantVisible ? camera.m_seeThroughFadeIn : camera.m_seeThroughFadeOut;
		const float target = wantVisible ? 1.0f : 0.0f;
		float& s = camera.m_runtimeSeeThroughStrength;
		const float step = (std::max)(speed, 0.01f) * dt;
		s = (s < target) ? (std::min)(s + step, target) : (std::max)(s - step, target);

		RuntimeSeeThrough::Settings settings{};
		settings.target = DirectX::XMFLOAT3(feet.x, feet.y + 0.9f, feet.z);
		// 等速で濃さを変えると、透け始め・戻り終わりがカクッと切り替わって見える。両端をゆるめる。
		settings.strength = s * s * (3.0f - 2.0f * s);
		settings.radius = camera.m_seeThroughRadius;
		// 足元より少し上から透かす。立っている床に穴が開かないようにする。
		settings.floorHeight = feet.y + 0.15f;
		settings.softness = camera.m_seeThroughSoftness;
		settings.minAlpha = camera.m_seeThroughMinAlpha;
		settings.viewPosition = DirectX::XMFLOAT3(eye.x, eye.y, eye.z);
		RuntimeSeeThrough::Set(settings);
		Debug::CpuScopeProfiler::Record("SeeThrough/strength (x100)", static_cast<double>(s) * 100.0);
		Debug::CpuScopeProfiler::Record("SeeThrough/camera to player (x100)", static_cast<double>((eye - feet).Length()) * 100.0);
	}
}

namespace
{
	// 角を曲がって追従点が壁の向こうに残った時、プレイヤー側へ寄せる速さ（秒、おおよそ届くまでの時間）。
	constexpr float kCornerCatchUpSeconds = 0.12f;

	// 追従点を決める。なめらかな追従が OFF、または追従対象が見つからなければ false（従来どおり直接付く）。
	bool ResolveSmartFollowAnchor(ECS::World& world, ECS::Entity cameraEntity, cmp_PlayerCamera& camera, Math::Vector3& outAnchor)
	{
		if (!camera.m_smartFollowEnabled)
		{
			PlayerCameraFollow::Reset(camera);
			return false;
		}
		const ECS::Entity target = TpsCameraRuntime::ResolveFollowTargetEntity(world, cameraEntity, camera);
		const auto* transform = target.IsValid() ? world.Get<ECS::TransformComponent>(target) : nullptr;
		if (!transform)
		{
			PlayerCameraFollow::Reset(camera);
			return false;
		}

		// 接地の判定はプレイヤーのもの。プレイヤー以外を追う時は常に接地扱い（＝高さもなめらかに追う）。
		bool grounded = true;
		if (const auto* player = world.Get<cmp_Player>(target))
		{
			grounded = player->m_grounded || player->m_gameOver;
		}

		// 巻き戻し・早送り中も見た目は実時間で動かす（ECS の dt は時間操作で変わるため）。
		float dt = static_cast<float>(FpsCounter::Instance().GetRawDeltaSeconds());
		if (!std::isfinite(dt) || dt <= 0.0f || dt > 0.10f) dt = 1.0f / 60.0f;

		const Math::Vector3 feet = transform->world.Translation();
		outAnchor = PlayerCameraFollow::Update(camera, feet, grounded, dt);

		// 物に寄った分だけ、遅れ（プレイヤーと追従点のずれ）を縮める。
		// 遅れの大きさ（走行中 約1.3m・最大 2.2m）は、カメラが離れている時の画面の見え方で決めてある。
		// カメラが物の手前へ寄って距離が 1/4 になると、同じ 1m の遅れが画面上では 4 倍に見え、
		// プレイヤーが画面の端や外へ出ていた。距離の比で縮めれば、画面上のずれはどの距離でもほぼ同じになる。
		// 追従の状態（m_runtimeFollowAnchor）は書き換えないので、カメラが離れていけば遅れも自然に元へ戻る。
		// 比はカメラの寄り具合（ばねでなめらかに変わる）なので、ここも急には変わらない。
		if (camera.m_runtimeCollisionDistanceValid && camera.m_runtimeRequestedCameraDistance > 1.0e-3f)
		{
			const float closeness = std::clamp(
				camera.m_runtimeCollisionDistance / camera.m_runtimeRequestedCameraDistance, 0.0f, 1.0f);
			outAnchor = feet + (outAnchor - feet) * closeness;
		}

		// 遅れて付いてくる追従点は、角を曲がった時は壁の中、段を上った時は床の下に残ることがある。
		// カメラの壁判定はこの追従点から飛ばすので、始点が壁や床の中だと何にも当たらず、
		// カメラごと壁・地面へめり込んでいた。そこで本当のプレイヤーの位置から追従点までを確かめ、
		// 間に物があれば、その手前まで追従点を引き寄せる。
		const Math::Vector3 lift(0.0f, camera.m_targetHeight, 0.0f);
		const Math::Vector3 playerPivot = feet + lift;
		const Math::Vector3 anchorPivot = outAnchor + lift;
		Math::Vector3 safePivot = anchorPivot;
		const auto isBlocked = [&](const Math::Vector3& pivot, Math::Vector3& outSafe)
		{
			outSafe = CameraCollisionUtility::ResolveSegmentCollision(world, target, camera, playerPivot, pivot);
			return CameraCollisionUtility::IsFiniteVector(outSafe) && (outSafe - pivot).LengthSquared() > 1.0e-8f;
		};
		if (!isBlocked(anchorPivot, safePivot)) return true;

		// 高い段へ登った時: 追従点が段の縁の下に残っている。
		// 以前は「プレイヤーへ向かう線の上の、ぶつかる手前」へ一気に引き寄せていた。
		// その点は段の側面のすぐ外・段の上面より下なので、カメラが地面すれすれまで下がり、
		// 中心へ戻ろうとする横の動きでまた段に入り、毎フレーム同じ所へ戻されて低いまま張り付いていた。
		// そこで横の位置はそのままに、段を越えられる一番低い高さまで「上へだけ」持ち上げる。
		// 持ち上げる量はプレイヤーが縁を越えていくのに合わせて少しずつ増えるので、視点は急に跳ねない。
		Math::Vector3 top = anchorPivot;
		top.y = (std::max)(anchorPivot.y, playerPivot.y);
		Math::Vector3 ignoredSafe{};
		if (top.y > anchorPivot.y + 1.0e-4f && !isBlocked(top, ignoredSafe))
		{
			float lo = anchorPivot.y; // 当たる高さ
			float hi = top.y;         // 当たらない高さ
			for (int i = 0; i < 7; ++i)
			{
				Math::Vector3 probe = anchorPivot;
				probe.y = 0.5f * (lo + hi);
				if (isBlocked(probe, ignoredSafe)) lo = probe.y;
				else hi = probe.y;
			}
			outAnchor.y = (std::min)(hi + 0.05f, top.y) - lift.y;
			camera.m_runtimeFollowAnchor.y = outAnchor.y;
			// 上へ向かう勢いは残し、下へ戻る勢いだけ消す（また段の中へ沈まないように）。
			camera.m_runtimeFollowVelocity.y = (std::max)(camera.m_runtimeFollowVelocity.y, 0.0f);
			// 高さの目標を持ち上げた高さより下にしない。下にすると、ばねが毎フレーム段の中へ引き戻す。
			camera.m_runtimeFollowGroundY = (std::max)(camera.m_runtimeFollowGroundY, outAnchor.y);
			return true;
		}

		// 上へ持ち上げても抜けない（壁沿いに歩いて角を曲がった時など）: 追従点をプレイヤーへ素早く、でもなめらかに寄せる。
		// 以前はぶつかる手前へ1フレームで引き寄せていたので、角を曲がるたびに注視点が一瞬で横へ飛び、
		// カメラが瞬間移動したように見えていた。
		// カメラの壁判定は本当のプレイヤーの位置から飛ばす（PostUpdate で collisionOrigin を渡す）ので、
		// 追従点が少しの間だけ壁の向こうに残っても、カメラは壁の裏へ回らない。
		{
			const float catchUp = 1.0f - std::exp(-dt / kCornerCatchUpSeconds);
			const Math::Vector3 safeAnchor = safePivot - lift;
			outAnchor = Math::Vector3::Lerp(outAnchor, safeAnchor, catchUp);
			// 追従の状態も同じだけ寄せ、勢いは寄せる向きと逆の分だけ消す（また壁の向こうへ戻らないように）。
			camera.m_runtimeFollowAnchor = Math::Vector3::Lerp(camera.m_runtimeFollowAnchor, safeAnchor, catchUp);
			// 横の追従は「動いた距離に合わせて付く点」へ寄るので、その点も同じだけ寄せる（壁の向こうへ引き戻されないように）。
			camera.m_runtimeFollowLeash = Math::Vector3::Lerp(camera.m_runtimeFollowLeash, safeAnchor, catchUp);
			camera.m_runtimeFollowVelocity *= (1.0f - catchUp);
			camera.m_runtimeFollowGroundY = (std::max)(camera.m_runtimeFollowGroundY, (std::min)(outAnchor.y, feet.y));
		}
		return true;
	}

	// 本当のプレイヤーの、カメラの壁判定の始点（足元 + 注視の高さ）。
	bool ResolvePlayerCollisionOrigin(ECS::World& world, ECS::Entity cameraEntity, cmp_PlayerCamera& camera, Math::Vector3& outOrigin)
	{
		const ECS::Entity target = TpsCameraRuntime::ResolveFollowTargetEntity(world, cameraEntity, camera);
		const auto* transform = target.IsValid() ? world.Get<ECS::TransformComponent>(target) : nullptr;
		if (!transform) return false;
		outOrigin = transform->world.Translation() + Math::Vector3(0.0f, camera.m_targetHeight, 0.0f);
		return CameraCollisionUtility::IsFiniteVector(outOrigin);
	}
}

namespace HRGen_sys_PlayerCamera
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_PlayerCamera);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<sys_PlayerCamera>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log) host.Log("sys_PlayerCamera: 再ビルドを要求しました");
	}
}

void ECS::sys_PlayerCamera::PostUpdate(ECS::World& world, float dt)
{
	(void)dt;
	world.View<cmp_PlayerCamera>(
		[&](ECS::Entity cameraEntity, cmp_PlayerCamera& camera)
		{
			Math::Vector3 anchor{};
			const bool smart = TpsCameraRuntime::ShouldRunCameraSimulation() &&
				ResolveSmartFollowAnchor(world, cameraEntity, camera, anchor);
			// 遅れて付いてくる追従点ではなく、本当のプレイヤーの位置からカメラの壁判定をする。
			Math::Vector3 collisionOrigin{};
			const bool hasOrigin = smart && ResolvePlayerCollisionOrigin(world, cameraEntity, camera, collisionOrigin);
			TpsCameraRuntime::UpdateOneTpsCamera(world, cameraEntity, camera, true, false,
				smart ? &anchor : nullptr, hasOrigin ? &collisionOrigin : nullptr);
			UpdateSeeThrough(world, camera);
		});
}

void ECS::sys_PlayerCamera::EditorPreview(ECS::World& world, float dt)
{
	(void)dt;
	world.View<cmp_PlayerCamera>(
		[&](ECS::Entity cameraEntity, cmp_PlayerCamera& camera)
		{
			// Edit 中は遅れずに付く。Play を始めた瞬間は、プレイヤーの位置から追従を始め直す。
			PlayerCameraFollow::Reset(camera);
			TpsCameraRuntime::UpdateOneTpsCamera(world, cameraEntity, camera, true, true);
		});
}

void ECS::sys_PlayerCamera::PreDraw(ECS::World& world)
{
	(void)world;
	// PlayerCameraはTPS派生として追従計算だけを担当する。
	// 描画に使うCameraの最終決定とSetToShader()はsys_Cameraへ集約する。
}

void Register_sys_PlayerCamera(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_PlayerCamera, 1000, &HRGen_sys_PlayerCamera::InstallFeature);
	}

	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_PlayerCamera, &HRGen_sys_PlayerCamera::Cmd_Rebuild);
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_PlayerCamera::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_PlayerCamera::kTypeKey);
		host.Log(message.c_str());
	}
}
