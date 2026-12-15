#include "Pch.h"
#include "Scr/Common/Particle/cmp_CpuParticleEmitter.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Scr/Common/Particle/ParticleNodeFunctions.h"

namespace ECS
{
	// CPUパーティクル。粒をCPUで動かし、画像ごとに1回のドローコールでまとめて描く（CpuScreenParticleSystem）。
	using sys_CpuParticleEmitter = ParticleEmitterSystem<cmp_CpuParticleEmitter, false>;
}

void ECS::cmp_CpuParticleEmitter::ExposeToEditor()
{
	DrawCueListEditor(false);
}

namespace HRGen_cmp_CpuParticleEmitter
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_CpuParticleEmitter);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 266;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Effect;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_CpuParticleEmitter>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_CpuParticleEmitter>(e)) w.Emplace<ECS::cmp_CpuParticleEmitter>(e);
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_CpuParticleEmitter>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_CpuParticleEmitter>(e)) c->ExposeToEditor();
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_CpuParticleEmitter>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_CpuParticleEmitter>(e);
		if (!c) c = w.Emplace<ECS::cmp_CpuParticleEmitter>(e);
		if (c) c->LoadData(in);
	}

	static void InstallSystem(ECS::World& world)
	{
		world.AddSystem<ECS::sys_CpuParticleEmitter>();
	}
}

void Register_cmp_CpuParticleEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_CpuParticleEmitter,
		HRGen_cmp_CpuParticleEmitter::kCategory,
		HRGen_cmp_CpuParticleEmitter::kOrder,
		&HRGen_cmp_CpuParticleEmitter::Has,
		&HRGen_cmp_CpuParticleEmitter::Add,
		&HRGen_cmp_CpuParticleEmitter::Remove,
		&HRGen_cmp_CpuParticleEmitter::Draw);

	bool systemRegistered = false;
	if (host.RegisterEcsInstaller)
	{
		systemRegistered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_CpuParticleEmitter, 969, &HRGen_cmp_CpuParticleEmitter::InstallSystem);
	}

	// CPU / GPU 両方の Cue を呼べる NodeGraph の「Particle」ノード。重複しないよう CPU 側でだけ登録する。
	ParticleNodeFunctions::Register(ownerId, host);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_CpuParticleEmitter::kTypeKey,
		HRGen_cmp_CpuParticleEmitter::kOrder,
		ownerId,
		&HRGen_cmp_CpuParticleEmitter::Has,
		&HRGen_cmp_CpuParticleEmitter::Add,
		&HRGen_cmp_CpuParticleEmitter::Save,
		&HRGen_cmp_CpuParticleEmitter::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_CpuParticleEmitter::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_CpuParticleEmitter::kTypeKey);
		host.Log(message.c_str());
		if (systemRegistered) host.Log("Registered HotReload ECS system: sys_CpuParticleEmitter");
	}
}
