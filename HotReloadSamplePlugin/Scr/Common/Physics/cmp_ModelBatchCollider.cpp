#include "Pch.h"
#include "Scr/Common/Physics/cmp_ModelBatchCollider.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_ModelBatchCollider::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["bodyMode"] = static_cast<int>(bodyMode);
	json["group"] = static_cast<uint16_t>(group);
	json["mask"] = static_cast<uint16_t>(mask);
	json["typeMask"] = typeMask;
	json["maxRuntimeColliders"] = maxRuntimeColliders;
	json["maxModelShapeColliders"] = maxModelShapeColliders;
	json["allowModelShapeColliders"] = allowModelShapeColliders;
	json["includeDeformableBatchRenderer"] = includeDeformableBatchRenderer;
	json["rebuildStaticWhenMoved"] = rebuildStaticWhenMoved;
	json["mergeStaticPrimitiveColliders"] = mergeStaticPrimitiveColliders;
	json["staticCompoundThreshold"] = staticCompoundThreshold;
	json["staticCompoundChunkSize"] = staticCompoundChunkSize;
	json["shape"] = {
		{ "type", static_cast<uint32_t>(shape.type) },
		{ "halfExtents", Json::array({ shape.halfExtents.x, shape.halfExtents.y, shape.halfExtents.z }) },
		{ "radius", shape.radius },
		{ "height", shape.height }
	};
}

void ECS::cmp_ModelBatchCollider::LoadData(const Json& json)
{
	Json beforeData = Json::object();
	SaveData(beforeData);

	enabled = json.value("enabled", enabled);
	bodyMode = static_cast<ColliderBodyMode>(std::clamp(json.value("bodyMode", static_cast<int>(bodyMode)), 0, 3));
	if (bodyMode == ColliderBodyMode::Dynamic) bodyMode = ColliderBodyMode::Static;
	group = static_cast<Physics::CollisionGroup>(json.value("group", static_cast<uint16_t>(group)));
	mask = static_cast<Physics::CollisionGroup>(json.value("mask", static_cast<uint16_t>(mask)));
	typeMask = json.value("typeMask", typeMask);
	maxRuntimeColliders = json.value("maxRuntimeColliders", maxRuntimeColliders);
	maxModelShapeColliders = json.value("maxModelShapeColliders", maxModelShapeColliders);
	allowModelShapeColliders = json.value("allowModelShapeColliders", allowModelShapeColliders);
	includeDeformableBatchRenderer = json.value("includeDeformableBatchRenderer", includeDeformableBatchRenderer);
	rebuildStaticWhenMoved = json.value("rebuildStaticWhenMoved", rebuildStaticWhenMoved);
	mergeStaticPrimitiveColliders = json.value("mergeStaticPrimitiveColliders", mergeStaticPrimitiveColliders);
	staticCompoundThreshold = json.value("staticCompoundThreshold", staticCompoundThreshold);
	staticCompoundChunkSize = json.value("staticCompoundChunkSize", staticCompoundChunkSize);

	if (json.contains("shape") && json["shape"].is_object())
	{
		const auto& s = json["shape"];
		shape.type = static_cast<Physics::ShapeType>(s.value("type", static_cast<uint32_t>(shape.type)));
		if (s.contains("halfExtents") && s["halfExtents"].is_array() && s["halfExtents"].size() >= 3)
		{
			shape.halfExtents.x = s["halfExtents"][0].get<float>();
			shape.halfExtents.y = s["halfExtents"][1].get<float>();
			shape.halfExtents.z = s["halfExtents"][2].get<float>();
		}
		shape.radius = s.value("radius", shape.radius);
		shape.height = s.value("height", shape.height);
	}

	SanitizeValues();
	Json afterData = Json::object();
	SaveData(afterData);
	if (afterData != beforeData)
	{
		++version;
		if (version == 0) version = 1;
	}
}

void ECS::cmp_ModelBatchCollider::ExposeToEditor()
{
	ImGui::TextWrapped("ModelBatchRendererの配置を使って、描画とは別に大量当たり判定を作ります。描画だけの草/葉/飾りには付けない方が軽くなります。");
	bool rebuild = ImGui::Checkbox("有効", &enabled);
	// プリセットは自分で作り直しを予約するので、ここまでの変更分は重ねて予約しない。
	if (EditorBatchCollider_Presets()) rebuild = false;
	rebuild |= EditorBatchCollider_BodyAndShape();
	rebuild |= EditorBatchCollider_CountAndSync();
	rebuild |= EditorBatchCollider_CollisionFilter();
	rebuild |= EditorBatchCollider_Runtime();
	if (rebuild) MarkRuntimeDirty();
}

// よく使う組み合わせ。押したら true。
bool ECS::cmp_ModelBatchCollider::EditorBatchCollider_Presets()
{
	using Physics::CollisionType;
	const auto bit = [](CollisionType t) { return static_cast<uint32_t>(t); };
	bool applied = false;
	ImGui::SeparatorText("プリセット");
	if (ImGui::Button("固定 Box 地形"))
	{
		ApplyPreset(ColliderBodyMode::Static, CollisionType::Ground, Physics::ShapeDesc::MakeBox(0.5f, 0.5f, 0.5f));
		applied = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("トリガー 球###Trigger Sphere"))
	{
		ApplyPreset(ColliderBodyMode::Trigger, CollisionType::Sensor, Physics::ShapeDesc::MakeSphere(0.5f));
		applied = true;
	}
	if (ImGui::Button("モデルメッシュ地形"))
	{
		ApplyPreset(ColliderBodyMode::Static, CollisionType::Ground, Physics::ShapeDesc::MakeTriMesh(nullptr, 0, nullptr, 0, false));
		applied = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("モデル凸包"))
	{
		ApplyPreset(ColliderBodyMode::Static, CollisionType::Ground, Physics::ShapeDesc::MakeConvexHull(nullptr, 0));
		applied = true;
	}
	if (ImGui::Button("遮蔽物（衝突＋視界）###Solid Occluder (Bump + Sight)"))
	{
		ApplyPresetMask(ColliderBodyMode::Static, bit(CollisionType::Bump) | bit(CollisionType::Sight), Physics::ShapeDesc::MakeConvexHull(nullptr, 0));
		applied = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("大きい静的地形###Large Static Terrain"))
	{
		ApplyPresetMask(ColliderBodyMode::Static,
			bit(CollisionType::Ground) | bit(CollisionType::Bump) | bit(CollisionType::Sight),
			Physics::ShapeDesc::MakeTriMesh(nullptr, 0, nullptr, 0, false));
		allowModelShapeColliders = true;
		maxModelShapeColliders = (std::max)(maxModelShapeColliders, 128);
		mergeStaticPrimitiveColliders = true;
		applied = true;
	}
	ImGui::TextDisabled("Solid OccluderはBump+Sight、Large Static TerrainはGround+Bump+SightのStatic TriMeshです。");
	return applied;
}

// 物理の種類と形状。変えたら true。
bool ECS::cmp_ModelBatchCollider::EditorBatchCollider_BodyAndShape()
{
	bool rebuild = false;
	ImGui::SeparatorText("ボディモード");
	static const char* const kBodyNames[] = {
		"Trigger / 当たり判定だけ",
		"Static / 固定物理",
		"Static / 固定物理",
		"Kinematic / 配置に追従する物理"
	};
	int modeValue = (bodyMode == ColliderBodyMode::Kinematic) ? 3 : (bodyMode == ColliderBodyMode::Trigger ? 0 : 1);
	if (ImGui::Combo("モード###Mode", &modeValue, kBodyNames, 4))
	{
		bodyMode = (modeValue == 0) ? ColliderBodyMode::Trigger : (modeValue == 3 ? ColliderBodyMode::Kinematic : ColliderBodyMode::Static);
		if (bodyMode == ColliderBodyMode::Trigger && group == Physics::CollisionGroup::Static) group = Physics::CollisionGroup::Trigger;
		if (bodyMode != ColliderBodyMode::Trigger && group == Physics::CollisionGroup::Trigger) group = Physics::CollisionGroup::Static;
		rebuild = true;
	}
	ImGui::TextDisabled("大量配置は描画側の配列に追従するため、DynamicはこのECSでは扱いません。落下物は通常のcmp_Colliderを使ってください。");

	ImGui::SeparatorText("形状 / まとめて変更###Shape / まとめて変更");
	static const char* const kShapeNames[] = { "箱型", "球", "Y軸カプセル", "Y軸円柱", "Y軸円錐", "モデル三角形メッシュ", "モデル凸包" };
	static const Physics::ShapeType kShapeTypes[] = {
		Physics::ShapeType::Box, Physics::ShapeType::Sphere, Physics::ShapeType::Capsule, Physics::ShapeType::CylinderY,
		Physics::ShapeType::ConeY, Physics::ShapeType::TriMesh, Physics::ShapeType::ConvexHull,
	};
	int shapeValue = 0;
	for (int i = 0; i < 7; ++i)
	{
		if (kShapeTypes[i] == shape.type) shapeValue = i;
	}
	if (ImGui::Combo("形状###Shape", &shapeValue, kShapeNames, 7))
	{
		switch (shapeValue)
		{
		case 1: shape = Physics::ShapeDesc::MakeSphere(shape.radius); break;
		case 2: shape = Physics::ShapeDesc::MakeCapsule(shape.radius, shape.height); break;
		case 3: shape = Physics::ShapeDesc::MakeCylinderY(shape.radius, shape.height); break;
		case 4: shape = Physics::ShapeDesc::MakeConeY(shape.radius, shape.height); break;
		case 5: shape = Physics::ShapeDesc::MakeTriMesh(nullptr, 0, nullptr, 0, false); break;
		case 6: shape = Physics::ShapeDesc::MakeConvexHull(nullptr, 0); break;
		default: shape = Physics::ShapeDesc::MakeBox(shape.halfExtents); break;
		}
		rebuild = true;
	}

	switch (shape.type)
	{
	case Physics::ShapeType::Box:
		rebuild |= ImGui::DragFloat3("半サイズ###Half Extents", &shape.halfExtents.x, 0.01f, 0.0001f, 100000.0f, "%.3f");
		break;
	case Physics::ShapeType::Sphere:
		rebuild |= ImGui::DragFloat("半径###Radius", &shape.radius, 0.01f, 0.0001f, 100000.0f, "%.3f");
		break;
	case Physics::ShapeType::Capsule:
	case Physics::ShapeType::CylinderY:
	case Physics::ShapeType::ConeY:
		rebuild |= ImGui::DragFloat("半径###Radius", &shape.radius, 0.01f, 0.0001f, 100000.0f, "%.3f");
		rebuild |= ImGui::DragFloat("高さ###Height", &shape.height, 0.01f, 0.0001f, 100000.0f, "%.3f");
		break;
	default:
		rebuild |= ImGui::Checkbox("許可モデル形状コライダー###Allow Model Shape Colliders", &allowModelShapeColliders);
		rebuild |= ImGui::DragInt("最大モデル形状コライダー###Max Model Shape Colliders", &maxModelShapeColliders, 1.0f, 0, 1024);
		ImGui::TextWrapped("メッシュ/凸包はインスタンス数ぶんBullet形状を作るため重いです。多い草・石などはBox/Sphereを推奨します。");
		break;
	}
	return rebuild;
}

bool ECS::cmp_ModelBatchCollider::EditorBatchCollider_CountAndSync()
{
	bool rebuild = false;
	ImGui::SeparatorText("数 / Sync");
	rebuild |= ImGui::DragInt("最大実行時コライダー###Max Runtime Colliders", &maxRuntimeColliders, 1.0f, 0, 20000);
	rebuild |= ImGui::Checkbox("Include 変形可能バッチレンダラー###Include Deformable Batch Renderer", &includeDeformableBatchRenderer);
	rebuild |= ImGui::Checkbox("Static When Movedを再生成###Rebuild Static When Moved", &rebuildStaticWhenMoved);
	if (bodyMode != ColliderBodyMode::Static) return rebuild;
	rebuild |= ImGui::Checkbox("静的バッチコライダーを結合###Merge Static Batch Colliders", &mergeStaticPrimitiveColliders);
	if (mergeStaticPrimitiveColliders)
	{
		rebuild |= ImGui::DragInt("Compound しきい値###Compound Threshold", &staticCompoundThreshold, 1.0f, 2, 20000);
		rebuild |= ImGui::DragInt("Compound チャンクサイズ###Compound Chunk Size", &staticCompoundChunkSize, 1.0f, 8, 512);
		ImGui::TextWrapped("Static Primitive/Model Shapeを空間ChunkごとのCompound Bodyへ統合します。形状を残したままBullet Broadphase object数を大きく減らします。");
	}
	return rebuild;
}

// 衝突 Group / Mask と Collision Type (接地・移動阻止・視線遮蔽など)。
bool ECS::cmp_ModelBatchCollider::EditorBatchCollider_CollisionFilter()
{
	using Physics::CollisionGroup;
	using Physics::CollisionType;
	bool rebuild = false;
	ImGui::SeparatorText("衝突フィルター");
	static const CollisionGroup kGroups[] = { CollisionGroup::Default, CollisionGroup::Static, CollisionGroup::Trigger, CollisionGroup::Ray };
	static const char* const kGroupNames[] = { "既定", "静的", "トリガー", "レイ" };
	int groupValue = 0;
	for (int i = 1; i < 4; ++i)
	{
		if (group == kGroups[i]) groupValue = i;
	}
	if (ImGui::Combo("グループ###Group", &groupValue, kGroupNames, 4))
	{
		group = kGroups[std::clamp(groupValue, 0, 3)];
		rebuild = true;
	}

	const auto drawMask = [&](const char* label, CollisionGroup g)
	{
		bool on = (static_cast<uint16_t>(mask) & static_cast<uint16_t>(g)) != 0;
		if (!ImGui::Checkbox(label, &on)) return;
		uint16_t m = static_cast<uint16_t>(mask);
		if (on) m |= static_cast<uint16_t>(g);
		else m &= ~static_cast<uint16_t>(g);
		mask = static_cast<CollisionGroup>(m);
		rebuild = true;
	};
	drawMask("Mask Default", CollisionGroup::Default);
	ImGui::SameLine(); drawMask("Mask Static", CollisionGroup::Static);
	drawMask("Mask Trigger", CollisionGroup::Trigger);
	ImGui::SameLine(); drawMask("Mask Ray", CollisionGroup::Ray);

	ImGui::SeparatorText("衝突タイプマスク");
	ImGui::TextDisabled("Groundは接地、Bumpは移動阻止、Sightは視線遮蔽です。用途に必要なTypeだけをONにしてください。");
	const auto bit = [](CollisionType t) { return static_cast<uint32_t>(t); };
	const std::pair<const char*, uint32_t> kTypePresets[] = {
		{ "Type Ground", bit(CollisionType::Ground) },
		{ "Type Bump", bit(CollisionType::Bump) },
		{ "Type Bump + Sight", bit(CollisionType::Bump) | bit(CollisionType::Sight) },
		{ "Type Sight", bit(CollisionType::Sight) },
	};
	for (size_t i = 0; i < std::size(kTypePresets); ++i)
	{
		if ((i % 2) == 1) ImGui::SameLine();
		// 下のチェックボックスと同じ名前なので、ID だけ分ける。
		ImGui::PushID(static_cast<int>(i));
		if (ImGui::Button(kTypePresets[i].first))
		{
			typeMask = kTypePresets[i].second;
			rebuild = true;
		}
		ImGui::PopID();
	}

	const auto drawTypeMask = [&](const char* label, CollisionType t)
	{
		const uint32_t b = bit(t);
		bool on = (typeMask & b) != 0u;
		if (!ImGui::Checkbox(label, &on)) return;
		if (on) typeMask |= b;
		else typeMask &= ~b;
		rebuild = true;
	};
	drawTypeMask("Type Default", CollisionType::Default);
	ImGui::SameLine(); drawTypeMask("Type Ground", CollisionType::Ground);
	drawTypeMask("Type Bump", CollisionType::Bump);
	ImGui::SameLine(); drawTypeMask("Type Sight", CollisionType::Sight);
	drawTypeMask("Type Event", CollisionType::Event);
	ImGui::SameLine(); drawTypeMask("Type Sensor", CollisionType::Sensor);
	return rebuild;
}

// 生成状況と、作り直しボタン。
bool ECS::cmp_ModelBatchCollider::EditorBatchCollider_Runtime()
{
	ImGui::SeparatorText("実行時");
	ImGui::Text("要求値: %u / 作成済み: %u", runtimeDesiredCount, runtimeCreatedCount);
	ImGui::TextWrapped("%s", runtimeStatus.c_str());
	if (runtimeWaitingForRenderer)
		ImGui::TextWrapped("同じEntityに cmp_ModelBatchRenderer または cmp_DeformableModelBatchRenderer が必要です。");
	if (runtimeWaitingForModelShape)
		ImGui::TextWrapped("モデル形状のCPU頂点/三角形を取得できるまで生成待ちです。");
	return ImGui::Button("Runtime Collidersを再生成###Rebuild Runtime Colliders");
}

namespace HRGen_cmp_ModelBatchCollider
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_ModelBatchCollider);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 405;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Physics;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_ModelBatchCollider>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_ModelBatchCollider>(e))
		{
			w.Emplace<ECS::cmp_ModelBatchCollider>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_ModelBatchCollider>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_ModelBatchCollider>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_ModelBatchCollider>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_ModelBatchCollider>(e);
		if (!c) c = w.Emplace<ECS::cmp_ModelBatchCollider>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_ModelBatchCollider(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_ModelBatchCollider,
		HRGen_cmp_ModelBatchCollider::kCategory,
		HRGen_cmp_ModelBatchCollider::kOrder,
		&HRGen_cmp_ModelBatchCollider::Has,
		&HRGen_cmp_ModelBatchCollider::Add,
		&HRGen_cmp_ModelBatchCollider::Remove,
		&HRGen_cmp_ModelBatchCollider::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_ModelBatchCollider::kTypeKey,
		HRGen_cmp_ModelBatchCollider::kOrder,
		ownerId,
		&HRGen_cmp_ModelBatchCollider::Has,
		&HRGen_cmp_ModelBatchCollider::Add,
		&HRGen_cmp_ModelBatchCollider::SaveMain,
		&HRGen_cmp_ModelBatchCollider::Load);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_ModelBatchCollider::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_ModelBatchCollider::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}
