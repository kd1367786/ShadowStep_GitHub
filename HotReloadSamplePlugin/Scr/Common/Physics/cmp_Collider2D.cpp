#include "Pch.h"
#include "Scr/Common/Physics/cmp_Collider2D.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

// ---- ヘッダーから移動したInspector補助処理 ----

void ECS::cmp_Collider2D::DrawFilterEditor(bool& changed)
{
	const char* groupNames[] = { "既定", "静的", "トリガー", "レイ" };
	Physics::CollisionGroup groups[] = {
		Physics::CollisionGroup::Default,
		Physics::CollisionGroup::Static,
		Physics::CollisionGroup::Trigger,
		Physics::CollisionGroup::Ray,
	};

	int groupIdx = 2;
	for (int i = 0; i < 4; ++i)
	{
		if (group == groups[i]) { groupIdx = i; break; }
	}
	if (ImGui::Combo("自分のGroup", &groupIdx, groupNames, 4))
	{
		group = groups[groupIdx];
		changed = true;
	}

	ImGui::TextUnformatted("衝突するGroup");
	if (ImGui::SmallButton("全部##Collider2DMask")) { mask = Physics::CollisionGroup::All; changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("なし##Collider2DMask")) { mask = static_cast<Physics::CollisionGroup>(0); changed = true; }

	auto maskHas = [&](Physics::CollisionGroup g) { return (static_cast<uint16_t>(mask) & static_cast<uint16_t>(g)) != 0; };
	auto maskSet = [&](Physics::CollisionGroup g, bool on)
	{
		uint16_t m = static_cast<uint16_t>(mask);
		const uint16_t bit = static_cast<uint16_t>(g);
		m = on ? (m | bit) : (m & ~bit);
		mask = static_cast<Physics::CollisionGroup>(m);
	};
	for (int i = 0; i < 4; ++i)
	{
		bool on = maskHas(groups[i]);
		if (ImGui::Checkbox(groupNames[i], &on)) { maskSet(groups[i], on); changed = true; }
	}

	ImGui::TextUnformatted("自分のType");
	if (ImGui::SmallButton("既定##Collider2DType")) { typeMask = static_cast<uint32_t>(Physics::CollisionType::Default); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("プレイヤー##Collider2DType")) { typeMask = static_cast<uint32_t>(Physics::CollisionType::Player); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("敵##Collider2DType")) { typeMask = static_cast<uint32_t>(Physics::CollisionType::Enemy); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("アイテム##Collider2DType")) { typeMask = static_cast<uint32_t>(Physics::CollisionType::Item); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("センサー##Collider2DType")) { typeMask = static_cast<uint32_t>(Physics::CollisionType::Sensor); changed = true; }

	if (ImGui::TreeNode("Typeを細かく選ぶ##Collider2DTypeTree"))
	{
		auto drawType = [&](const char* label, Physics::CollisionType bit)
		{
			const uint32_t b = static_cast<uint32_t>(bit);
			bool on = (typeMask & b) != 0u;
			if (ImGui::Checkbox(label, &on))
			{
				typeMask = on ? (typeMask | b) : (typeMask & ~b);
				changed = true;
			}
		};
		drawType("Default", Physics::CollisionType::Default);
		drawType("Ground", Physics::CollisionType::Ground);
		drawType("Bump", Physics::CollisionType::Bump);
		drawType("Damage", Physics::CollisionType::Damage);
		drawType("Event", Physics::CollisionType::Event);
		drawType("Player", Physics::CollisionType::Player);
		drawType("Enemy", Physics::CollisionType::Enemy);
		drawType("NPC", Physics::CollisionType::NPC);
		drawType("Item", Physics::CollisionType::Item);
		drawType("Sensor", Physics::CollisionType::Sensor);
		drawType("Camera", Physics::CollisionType::Camera);
		ImGui::TreePop();
	}
}



// ---- エディタ表示・保存/読込 ----

void ECS::cmp_Collider2D::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["plane"] = static_cast<int>(plane);
	json["shape"] = {
		{ "type", static_cast<int>(shape.type) },
		{ "localOffset", Json::array({ shape.localOffset.x, shape.localOffset.y }) },
		{ "halfSize", Json::array({ shape.halfSize.x, shape.halfSize.y }) },
		{ "radius", shape.radius }
	};
	json["group"] = static_cast<uint16_t>(group);
	json["mask"] = static_cast<uint16_t>(mask);
	json["typeMask"] = typeMask;
	json["debugDraw"] = debugDraw;
}

void ECS::cmp_Collider2D::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	plane = static_cast<Collider2DPlane>(std::clamp(json.value("plane", static_cast<int>(plane)), 0, 1));

	if (json.contains("shape") && json["shape"].is_object())
	{
		const auto& s = json["shape"];
		shape.type = static_cast<Collider2DShapeType>(std::clamp(s.value("type", static_cast<int>(shape.type)), 0, 2));
		LoadVec2(s, "localOffset", shape.localOffset);
		LoadVec2(s, "halfSize", shape.halfSize);
		shape.radius = s.value("radius", shape.radius);
	}

	group = static_cast<Physics::CollisionGroup>(json.value("group", static_cast<uint16_t>(group)));
	mask = static_cast<Physics::CollisionGroup>(json.value("mask", static_cast<uint16_t>(mask)));
	typeMask = json.value("typeMask", typeMask);
	debugDraw = json.value("debugDraw", debugDraw);

	Sanitize();
	++version;
	ClearRuntime();
}

void ECS::cmp_Collider2D::ExposeToEditor()
{
	bool changed = false;

	changed |= ImGui::Checkbox("有効", &enabled);
	ImGui::TextWrapped("2D用の軽量当たり判定です。Bulletの押し返しは行わず、Point / Rect / Circle の重なりをECS内で判定します。");

	ImGui::SeparatorText("形状");
	const char* planeNames[] = { "XY（Sprite2D向け）", "XZ（床上の2D判定向け）" };
	int planeIndex = static_cast<int>(plane);
	if (ImGui::Combo("判定平面", &planeIndex, planeNames, IM_ARRAYSIZE(planeNames)))
	{
		plane = static_cast<Collider2DPlane>(std::clamp(planeIndex, 0, 1));
		changed = true;
	}

	const char* shapeNames[] = { "ポイント", "四角", "円" };
	int shapeIndex = static_cast<int>(shape.type);
	if (ImGui::Combo("形", &shapeIndex, shapeNames, IM_ARRAYSIZE(shapeNames)))
	{
		shape.type = static_cast<Collider2DShapeType>(std::clamp(shapeIndex, 0, 2));
		changed = true;
	}

	changed |= ImGui::DragFloat2("ローカル位置", &shape.localOffset.x, 0.01f);
	switch (shape.type)
	{
	case Collider2DShapeType::Point:
		ImGui::TextDisabled("ポイントは位置だけを持ちます。四角や円に含まれた時にHitします。");
		break;
	case Collider2DShapeType::Rect:
		changed |= ImGui::DragFloat2("半サイズ", &shape.halfSize.x, 0.01f, 0.001f, 100000.0f);
		ImGui::Text("全サイズ: %.3f / %.3f", shape.halfSize.x * 2.0f, shape.halfSize.y * 2.0f);
		break;
	case Collider2DShapeType::Circle:
		changed |= ImGui::DragFloat("半径", &shape.radius, 0.01f, 0.001f, 100000.0f);
		ImGui::Text("直径: %.3f", shape.radius * 2.0f);
		break;
	default:
		shape.type = Collider2DShapeType::Rect;
		changed = true;
		break;
	}

	if (ImGui::SmallButton("ポイント")) { shape = Collider2DShapeDesc::MakePoint(); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("小さい四角")) { shape = Collider2DShapeDesc::MakeRect(0.25f, 0.25f); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("標準四角")) { shape = Collider2DShapeDesc::MakeRect(0.5f, 0.5f); changed = true; }
	ImGui::SameLine();
	if (ImGui::SmallButton("円")) { shape = Collider2DShapeDesc::MakeCircle(0.5f); changed = true; }

	ImGui::SeparatorText("種類分け");
	DrawFilterEditor(changed);
	changed |= ImGui::Checkbox("デバッグ表示用", &debugDraw);

	ImGui::SeparatorText("実行時");
	ImGui::Text("形状: %s / 平面: %s", ShapeName(shape.type), PlaneName(plane));
	ImGui::Text("接触中: %s / 件数: %d", isTouchingNow ? "true" : "false", overlapCount);
	ImGui::Text("バージョン: %u", version);
	ImGui::TextWrapped("%s", runtimeStatus.c_str());

	if (changed)
	{
		Sanitize();
		++version;
	}
}

namespace HRGen_cmp_Collider2D
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Collider2D);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr const char* kLegacyTypeKey = "Collider2DComponent";
	static constexpr int kOrder = 405;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Physics;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_Collider2D>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (!w.Has<ECS::cmp_Collider2D>(e))
		{
			w.Emplace<ECS::cmp_Collider2D>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_Collider2D>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_Collider2D>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_Collider2D>(e);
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
		auto* c = w.Get<ECS::cmp_Collider2D>(e);
		if (!c) c = w.Emplace<ECS::cmp_Collider2D>(e);
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}
		if (c) c->LoadData(in);
	}
}


void Register_cmp_Collider2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Collider2D,
		HRGen_cmp_Collider2D::kCategory,
		HRGen_cmp_Collider2D::kOrder,
		&HRGen_cmp_Collider2D::Has,
		&HRGen_cmp_Collider2D::Add,
		&HRGen_cmp_Collider2D::Remove,
		&HRGen_cmp_Collider2D::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_Collider2D::kTypeKey,
		HRGen_cmp_Collider2D::kOrder,
		ownerId,
		&HRGen_cmp_Collider2D::Has,
		&HRGen_cmp_Collider2D::Add,
		&HRGen_cmp_Collider2D::SaveMain,
		&HRGen_cmp_Collider2D::Load);

	factory.RegisterRawOwned(
		HRGen_cmp_Collider2D::kLegacyTypeKey,
		HRGen_cmp_Collider2D::kOrder + 10000,
		ownerId,
		&HRGen_cmp_Collider2D::Has,
		&HRGen_cmp_Collider2D::Add,
		&HRGen_cmp_Collider2D::SaveAlias,
		&HRGen_cmp_Collider2D::Load);


	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Collider2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Collider2D::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
