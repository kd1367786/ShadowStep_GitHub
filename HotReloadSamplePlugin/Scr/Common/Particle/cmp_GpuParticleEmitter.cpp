#include "Pch.h"
#include "Scr/Common/Particle/cmp_GpuParticleEmitter.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace ECS
{
	// GPUパーティクル。粒の状態をGPUのバッファに置き、Compute Shaderで動かして描く（GpuScreenParticleSystem）。
	using sys_GpuParticleEmitter = ParticleEmitterSystem<cmp_GpuParticleEmitter, true>;
}

void ECS::cmp_GpuParticleEmitter::ExposeToEditor()
{
	DrawCueListEditor(true);
}

namespace HRGen_cmp_GpuParticleEmitter
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_GpuParticleEmitter);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 267;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Effect;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_GpuParticleEmitter>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_GpuParticleEmitter>(e)) w.Emplace<ECS::cmp_GpuParticleEmitter>(e);
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_GpuParticleEmitter>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_GpuParticleEmitter>(e)) c->ExposeToEditor();
	}

	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_GpuParticleEmitter>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_GpuParticleEmitter>(e);
		if (!c) c = w.Emplace<ECS::cmp_GpuParticleEmitter>(e);
		if (c) c->LoadData(in);
	}

	static void InstallSystem(ECS::World& world)
	{
		world.AddSystem<ECS::sys_GpuParticleEmitter>();
	}
}

void Register_cmp_GpuParticleEmitter(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_GpuParticleEmitter,
		HRGen_cmp_GpuParticleEmitter::kCategory,
		HRGen_cmp_GpuParticleEmitter::kOrder,
		&HRGen_cmp_GpuParticleEmitter::Has,
		&HRGen_cmp_GpuParticleEmitter::Add,
		&HRGen_cmp_GpuParticleEmitter::Remove,
		&HRGen_cmp_GpuParticleEmitter::Draw);

	bool systemRegistered = false;
	if (host.RegisterEcsInstaller)
	{
		systemRegistered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_GpuParticleEmitter, 970, &HRGen_cmp_GpuParticleEmitter::InstallSystem);
	}

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_GpuParticleEmitter::kTypeKey,
		HRGen_cmp_GpuParticleEmitter::kOrder,
		ownerId,
		&HRGen_cmp_GpuParticleEmitter::Has,
		&HRGen_cmp_GpuParticleEmitter::Add,
		&HRGen_cmp_GpuParticleEmitter::Save,
		&HRGen_cmp_GpuParticleEmitter::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_GpuParticleEmitter::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_GpuParticleEmitter::kTypeKey);
		host.Log(message.c_str());
		if (systemRegistered) host.Log("Registered HotReload ECS system: sys_GpuParticleEmitter");
	}
}
