#include "Pch.h"
#include "Scr/Common/Physics/cmp_ContactColorChange.h"

#include "Framework/ECS/ECSComponentFactory.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_ContactColorChange::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["applyToModelRenderer"] = applyToModelRenderer;
	json["applyToSpriteRenderer"] = applyToSpriteRenderer;
	json["restoreNormalColorWhenNotTouching"] = restoreNormalColorWhenNotTouching;
	json["targetTypeMask"] = targetTypeMask;
	json["normalColor"] = Json::array({ normalColor.x, normalColor.y, normalColor.z, normalColor.w });
	json["touchColor"] = Json::array({ touchColor.x, touchColor.y, touchColor.z, touchColor.w });
}

void ECS::cmp_ContactColorChange::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	applyToModelRenderer = json.value("applyToModelRenderer", applyToModelRenderer);
	applyToSpriteRenderer = json.value("applyToSpriteRenderer", applyToSpriteRenderer);
	restoreNormalColorWhenNotTouching = json.value("restoreNormalColorWhenNotTouching", restoreNormalColorWhenNotTouching);
	targetTypeMask = json.value("targetTypeMask", targetTypeMask);

	auto loadColor = [](const Json& src, const char* key, DirectX::XMFLOAT4& c)
	{
		if (!src.contains(key) || !src[key].is_array() || src[key].size() < 4) return;
		c.x = src[key][0].get<float>();
		c.y = src[key][1].get<float>();
		c.z = src[key][2].get<float>();
		c.w = src[key][3].get<float>();
	};
	loadColor(json, "normalColor", normalColor);
	loadColor(json, "touchColor", touchColor);

	if (targetTypeMask == 0u)
		targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

	isTouchingNow = false;
	overlapCount = 0;
}

void ECS::cmp_ContactColorChange::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);
	ImGui::TextWrapped("同じオブジェクトに Collider を付けると、接触中だけ色を変えます。物理を使う場合でも Collider 側に接触センサーが自動で作られます。");

	ImGui::SeparatorText("反映先");
	ImGui::Checkbox("3Dモデルの色を変える", &applyToModelRenderer);
	ImGui::Checkbox("2Dスプライトの色を変える", &applyToSpriteRenderer);
	ImGui::Checkbox("離れたら通常色に戻す", &restoreNormalColorWhenNotTouching);

	if (!applyToModelRenderer && !applyToSpriteRenderer)
	{
		ImGui::TextDisabled("反映先が選ばれていないため、色は変わりません。");
	}

	ImGui::SeparatorText("色");
	ImGui::ColorEdit4("通常色", &normalColor.x);
	ImGui::ColorEdit4("接触中の色", &touchColor.x);
	if (ImGui::SmallButton("白 → 赤"))
	{
		normalColor = { 1.0f, 1.0f, 1.0f, 1.0f };
		touchColor = { 1.0f, 0.25f, 0.25f, 1.0f };
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("白 → 緑"))
	{
		normalColor = { 1.0f, 1.0f, 1.0f, 1.0f };
		touchColor = { 0.25f, 1.0f, 0.35f, 1.0f };
	}

	ImGui::SeparatorText("対象フィルター");
	ImGui::TextWrapped("どの種類に触れた時だけ反応するかを選びます。よく分からない場合は「全部」で問題ありません。");
	if (ImGui::SmallButton("全部##ContactType")) targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);
	ImGui::SameLine();
	if (ImGui::SmallButton("プレイヤー/敵/アイテム/センサー"))
	{
		targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player)
			| static_cast<uint32_t>(Physics::CollisionType::Enemy)
			| static_cast<uint32_t>(Physics::CollisionType::NPC)
			| static_cast<uint32_t>(Physics::CollisionType::Item)
			| static_cast<uint32_t>(Physics::CollisionType::Sensor);
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("ダメージのみ")) targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Damage);

	if (ImGui::TreeNode("細かく選ぶ"))
	{
		auto drawType = [&](const char* label, Physics::CollisionType bit)
		{
			const uint32_t b = static_cast<uint32_t>(bit);
			bool on = (targetTypeMask & b) != 0u;
			if (ImGui::Checkbox(label, &on))
				targetTypeMask = on ? (targetTypeMask | b) : (targetTypeMask & ~b);
		};

		drawType("Default", Physics::CollisionType::Default);
		drawType("Ground", Physics::CollisionType::Ground);
		drawType("Bump", Physics::CollisionType::Bump);
		drawType("Damage", Physics::CollisionType::Damage);
		drawType("DamageLine", Physics::CollisionType::DamageLine);
		drawType("Sight", Physics::CollisionType::Sight);
		drawType("Event", Physics::CollisionType::Event);
		ImGui::Separator();
		drawType("Player", Physics::CollisionType::Player);
		drawType("Enemy", Physics::CollisionType::Enemy);
		drawType("NPC", Physics::CollisionType::NPC);
		drawType("Item", Physics::CollisionType::Item);
		drawType("Sensor", Physics::CollisionType::Sensor);
		drawType("Camera", Physics::CollisionType::Camera);

		ImGui::TreePop();
	}

	if (targetTypeMask == 0u)
		targetTypeMask = static_cast<uint32_t>(Physics::CollisionType::All);

	ImGui::SeparatorText("実行中の状態");
	ImGui::Text("状態: %s", isTouchingNow ? "接触中" : "未接触");
	ImGui::Text("接触数: %d", overlapCount);
	ImGui::Text("対象TypeMask: 0x%08X", static_cast<unsigned>(targetTypeMask));
}

namespace HRGen_cmp_ContactColorChange
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_ContactColorChange);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr const char* kLegacyTypeKey = "ContactColorChangeComponent";
	static constexpr int kOrder = 410;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Physics;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_ContactColorChange>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::cmp_ContactColorChange>(e))
		{
			w.Emplace<ECS::cmp_ContactColorChange>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_ContactColorChange>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_ContactColorChange>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ContactColorChange>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static bool SaveAlias(ECS::World&, ECS::Entity, Json&)
	{
		return false;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_ContactColorChange>(e);
		if (!c) c = w.Emplace<ECS::cmp_ContactColorChange>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ContactColorChange(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_ContactColorChange,
		HRGen_cmp_ContactColorChange::kCategory,
		HRGen_cmp_ContactColorChange::kOrder,
		&HRGen_cmp_ContactColorChange::Has,
		&HRGen_cmp_ContactColorChange::Add,
		&HRGen_cmp_ContactColorChange::Remove,
		&HRGen_cmp_ContactColorChange::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_ContactColorChange::kTypeKey,
		HRGen_cmp_ContactColorChange::kOrder,
		ownerId,
		&HRGen_cmp_ContactColorChange::Has,
		&HRGen_cmp_ContactColorChange::Add,
		&HRGen_cmp_ContactColorChange::SaveMain,
		&HRGen_cmp_ContactColorChange::Load);

	// 古い保存シーンが以前の EngineCore キーでも読み込めるようにする。
	// ただしこの別名は保存しないため、JSON内でコンポーネントが重複しない。
	factory.RegisterRawOwned(
		HRGen_cmp_ContactColorChange::kLegacyTypeKey,
		HRGen_cmp_ContactColorChange::kOrder + 10000,
		ownerId,
		&HRGen_cmp_ContactColorChange::Has,
		&HRGen_cmp_ContactColorChange::Add,
		&HRGen_cmp_ContactColorChange::SaveAlias,
		&HRGen_cmp_ContactColorChange::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ContactColorChange::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ContactColorChange::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
