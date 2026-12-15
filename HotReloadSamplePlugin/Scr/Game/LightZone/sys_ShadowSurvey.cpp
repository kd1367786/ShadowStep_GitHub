#include "Pch.h"
#include "Scr/Game/LightZone/sys_ShadowSurvey.h"
#include "Framework/Core/ExceptionDiagnostics.h"

#include <cstdlib>

#include "Scr/Game/Stage/cmp_Goal.h"
#include "Scr/Game/Gimmick/cmp_KeyItem.h"
#include "Scr/Game/Player/cmp_Player.h"
#include "Scr/Common/Move/EntityTransformUtility.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Framework/Runtime/EditorRuntimeState.h"

namespace
{
	constexpr int kHalfCells = 24;          // -24..24 m
	constexpr float kCell = 1.0f;
	constexpr float kTop = 40.0f;
	constexpr float kBottom = -20.0f;

	Math::Vector3 SceneToSun()
	{
		Math::Vector3 v{};
		try
		{
			const auto& light = ShaderManager::Instance().Standard().GetLightData();
			if (light.lightCount > 0) v = Math::Vector3(-light.lights[0].position.x, -light.lights[0].position.y, -light.lights[0].position.z);
			if (v.LengthSquared() < 1.0e-8f) v = Math::Vector3(light.skySunDirection.x, light.skySunDirection.y, light.skySunDirection.z);
		}
		catch (...)
		{
			static std::atomic_flag s_exceptionReported = ATOMIC_FLAG_INIT;
			Debug::LogCaughtExceptionOnceNoThrow(s_exceptionReported, "sys_ShadowSurvey", "太陽光の方向取得（取得できない場合は既定方向）");
		}
		if (v.LengthSquared() < 1.0e-8f) v = Math::Vector3(0.35f, 0.72f, -0.45f);
		v.Normalize();
		return v;
	}

	std::string SceneName()
	{
		std::string path = SceneManager::Instance().GetCurrentSceneJsonPath();
		const size_t slash = path.find_last_of("/\\");
		if (slash != std::string::npos) path = path.substr(slash + 1);
		const size_t dot = path.find_last_of('.');
		if (dot != std::string::npos) path = path.substr(0, dot);
		return path.empty() ? std::string("scene") : path;
	}
}

void ECS::sys_ShadowSurvey::PostUpdate(World& world, float /*dt*/)
{
	if (m_enabled < 0)
	{
		char* env = nullptr;
		size_t length = 0;
		m_enabled = (_dupenv_s(&env, &length, "PROJECT1_SHADOW_SURVEY") == 0 && env && env[0] == '1') ? 1 : 0;
		std::free(env);
	}
	if (m_enabled == 0) return;
	try { if (!EditorRuntimeState::ShouldRunGameSimulation()) return; }
	catch (...) { return; }

	// 読み込み直後は Collider が数フレームかけてそろうので、Play が始まってから少し待つ。
	m_warmupSeconds += 1.0f / 60.0f;
	if (m_warmupSeconds < 8.0f) return;   // 重い Mesh Collider は開始演出のあとにそろう

	const float hour = GamePauseState::GetTimeOfDayHour();
	if (!std::isfinite(hour)) return;
	// 時刻が戻った（リトライ・巻き戻し）時は、そこから測り直す。
	if (m_nextHour < 0.0f || hour + 0.01f < m_lastHour) m_nextHour = std::floor(hour * 2.0f) / 2.0f;
	m_lastHour = hour;
	if (hour + 1.0e-3f < m_nextHour) return;
	m_nextHour = std::floor(hour * 2.0f) / 2.0f + 0.5f;

	// Player の Collider はレイから外す。
	void* playerUser = nullptr;
	auto* physicsSystem = world.GetSystem<ECS::sys_PhysicsCollider>();
	Math::Vector3 playerPos{};
	world.ViewAll<cmp_Player>([&](Entity e, cmp_Player&)
		{
			if (physicsSystem) playerUser = physicsSystem->GetColliderUserPointer(e);
			playerPos = ECS::EntityTransformUtility::BuildFreshWorld(world, e).Translation();
		});

	std::vector<Math::Vector3> goals, keys;
	world.ViewAll<cmp_Goal>([&](Entity e, cmp_Goal&) { goals.push_back(ECS::EntityTransformUtility::BuildFreshWorld(world, e).Translation()); });
	world.ViewAll<cmp_KeyItem>([&](Entity e, cmp_KeyItem&) { keys.push_back(ECS::EntityTransformUtility::BuildFreshWorld(world, e).Translation()); });

	const Math::Vector3 sun = SceneToSun();
	auto& physics = Physics::PhysicsWorld::Instance();
	const Physics::CollisionGroup groundMask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
	const Physics::CollisionGroup shadowMask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static | Physics::CollisionGroup::Trigger;
	const uint32_t allTypes = static_cast<uint32_t>(Physics::CollisionType::All);

	auto isNear = [](const std::vector<Math::Vector3>& list, float x, float z)
	{
		for (const auto& p : list)
			if (std::fabs(p.x - x) <= 0.5f && std::fabs(p.z - z) <= 0.5f) return true;
		return false;
	};

	std::string shadowMap, heightMap;
	int shaded = 0, ground = 0;
	for (int iz = kHalfCells; iz >= -kHalfCells; --iz)        // 上の行が +Z
	{
		for (int ix = -kHalfCells; ix <= kHalfCells; ++ix)
		{
			const float x = ix * kCell, z = iz * kCell;
			Physics::RaycastHit down{};
			const bool hasGround = physics.RaycastIgnoringUserByGroupOnly(
				{ x, kTop, z }, { x, kBottom, z }, down, playerUser, groundMask, allTypes) && down.hit;
			char c = ' ';
			char h = ' ';
			if (hasGround)
			{
				++ground;
				const Math::Vector3 foot(down.point.x, down.point.y + 0.25f, down.point.z);   // sys_Player と同じ高さ（足元 0.25m）
				const Math::Vector3 from = foot + sun * 0.25f;
				const Math::Vector3 to = from + sun * 120.0f;
				Physics::RaycastHit hit{};
				const bool blocked = physics.RaycastIgnoringUserByGroupOnly(
					{ from.x, from.y, from.z }, { to.x, to.y, to.z }, hit, playerUser, shadowMask, allTypes) && hit.hit;
				c = blocked ? '#' : '.';
				if (blocked) ++shaded;
				const int level = static_cast<int>(std::floor(down.point.y + 0.5f));
				h = level < 0 ? '-' : (level > 9 ? '+' : static_cast<char>('0' + level));
			}
			// 目印は 影なら大文字、日向なら小文字。
			const bool lit = c == '.';
			if (isNear(goals, x, z)) c = lit ? 'g' : 'G';
			else if (isNear(keys, x, z)) c = lit ? 'k' : 'K';
			else if (std::fabs(playerPos.x - x) <= 0.5f && std::fabs(playerPos.z - z) <= 0.5f) c = lit ? 'p' : 'P';
			shadowMap += c;
			heightMap += h;
		}
		shadowMap += '\n';
		heightMap += '\n';
	}

	// 物理がまだそろっていない（読み込み直後）。島の地面は 1000 マス以上あるので、少なければ次のフレームで測り直す
	if (ground < 200) { m_nextHour = -1.0f; return; }

	try
	{
		const std::filesystem::path dir = std::filesystem::path("AssetCache") / "ShadowSurvey";
		std::filesystem::create_directories(dir);
		const std::filesystem::path file = dir / (SceneName() + ".txt");
		std::ofstream out(file, m_samples == 0 ? std::ios::trunc : std::ios::app);
		char header[256];
		std::snprintf(header, sizeof(header),
			"=== hour %.2f  sun(%.2f,%.2f,%.2f)  shaded %d / ground %d  ('#'=shadow '.'=sun ' '=void G/g=goal K/k=key P/p=player (upper=shadow), +Z is up, x -24..24)\n",
			hour, sun.x, sun.y, sun.z, shaded, ground);
		out << header << shadowMap;
		// 高さの地図は毎回別のファイルへ上書きする（読み込み直後は Collider がまだ全部そろっていないため）。
		std::ofstream heights(dir / (SceneName() + "_height.txt"), std::ios::trunc);
		heights << "surface height (floor m, '-' below 0, '+' above 9), +Z is up, x -24..24, hour " << hour << "\n" << heightMap;
		++m_samples;
	}
	catch (...)
	{
		Debug::LogCaughtExceptionNoThrow("sys_ShadowSurvey", "ShadowSurveyの計測結果ファイル出力");
	}
}

namespace HRGen_sys_ShadowSurvey
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_ShadowSurvey);
	static void InstallFeature(ECS::World& world) { world.AddSystem<ECS::sys_ShadowSurvey>(); }
}

void Register_sys_ShadowSurvey(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene;
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(
			host, "Default", sys_ShadowSurvey, 2000, &HRGen_sys_ShadowSurvey::InstallFeature);
	}
	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_ShadowSurvey::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_ShadowSurvey::kTypeKey);
		host.Log(message.c_str());
	}
}
