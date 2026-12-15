#include "Pch.h"
#include "Scr/Common/Physics/cmp_Collider.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"

namespace HRGen_cmp_Collider
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_Collider);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr const char* kLegacyTypeKey = "ColliderComponent";
	static constexpr int kOrder = 400;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Physics;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_Collider>(e);
	}

	static void Reserve(ECS::World& w, size_t entityCapacity, size_t denseCount)
	{
		w.ReserveStorage<ECS::cmp_Collider>(entityCapacity, denseCount);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_Collider>(e))
		{
			w.Emplace<ECS::cmp_Collider>(e);
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		w.Remove<ECS::cmp_Collider>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_Collider>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_Collider>(e);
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
		auto* c = w.Get<ECS::cmp_Collider>(e);
		if (!c) c = w.Emplace<ECS::cmp_Collider>(e);
		if (c) c->LoadData(in);
	}
}

void Register_cmp_Collider(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_Collider,
		HRGen_cmp_Collider::kCategory,
		HRGen_cmp_Collider::kOrder,
		&HRGen_cmp_Collider::Has,
		&HRGen_cmp_Collider::Add,
		&HRGen_cmp_Collider::Remove,
		&HRGen_cmp_Collider::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_Collider::kTypeKey,
		HRGen_cmp_Collider::kOrder,
		ownerId,
		&HRGen_cmp_Collider::Has,
		&HRGen_cmp_Collider::Add,
		&HRGen_cmp_Collider::SaveMain,
		&HRGen_cmp_Collider::Load,
		nullptr,
		&HRGen_cmp_Collider::Reserve);

	// 古い保存シーンが以前の EngineCore キーでも読み込めるようにする。
	// ただしこの別名は保存しないため、JSON内でコンポーネントが重複しない。
	factory.RegisterRawOwned(
		HRGen_cmp_Collider::kLegacyTypeKey,
		HRGen_cmp_Collider::kOrder + 10000,
		ownerId,
		&HRGen_cmp_Collider::Has,
		&HRGen_cmp_Collider::Add,
		&HRGen_cmp_Collider::SaveAlias,
		&HRGen_cmp_Collider::Load,
		nullptr,
		&HRGen_cmp_Collider::Reserve);


	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_Collider::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_Collider::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}


namespace ECS
{
	void cmp_Collider::SaveData(Json& json) const
	{
				json["enabled"] = enabled;
				json["isTrigger"] = (bodyMode == ColliderBodyMode::Trigger);
				json["bodyMode"] = static_cast<int>(bodyMode);
				json["group"] = static_cast<uint16_t>(group);
				json["mask"] = static_cast<uint16_t>(mask);
				json["typeMask"] = typeMask;
				json["emitNodeCollisionEvents"] = emitNodeCollisionEvents;
				json["nodeEventTargetTypeMask"] = nodeEventTargetTypeMask;
				json["nodeEventRepeatHit"] = nodeEventRepeatHit;
				json["nodeEventName"] = nodeEventName;
				json["allowDynamicMeshCollider"] = allowDynamicMeshCollider;
				json["meshFollowAnimation"] = meshFollowAnimation;
				json["meshAnimationMaxParts"] = meshAnimationMaxParts;
				json["meshAnimationMinBoneWeight"] = meshAnimationMinBoneWeight;
				json["createContactSensor"] = createContactSensor;
				json["mass"] = mass;
				json["friction"] = friction;
				json["restitution"] = restitution;
				json["linearDamping"] = linearDamping;
				json["angularDamping"] = angularDamping;
				json["lockMoveX"] = lockMoveX;
				json["lockMoveY"] = lockMoveY;
				json["lockMoveZ"] = lockMoveZ;
				json["lockRotX"] = lockRotX;
				json["lockRotY"] = lockRotY;
				json["lockRotZ"] = lockRotZ;
				json["shape"] = {
					{ "type", static_cast<uint32_t>(shape.type) },
					{ "halfExtents", Json::array({ shape.halfExtents.x, shape.halfExtents.y, shape.halfExtents.z }) },
					{ "radius", shape.radius },
					{ "height", shape.height },
					{ "planeNormal", Json::array({ shape.planeNormal.x, shape.planeNormal.y, shape.planeNormal.z }) },
					{ "planeConstant", shape.planeConstant },
					{ "useGImpact", shape.mesh.useGImpact }
				};
			}
}


namespace ECS
{
	void cmp_Collider::LoadData(const Json& json)
	{
				// Fresh Scene loadではbefore/after JSON生成が大量Entity分の無駄になる。
				// 既にserialized dataを適用済みのcomponentだけ比較して、warm reload時の
				// unnecessary version++を防ぐ。
				const bool compareSerializedState = serializedStateLoaded;
				Json beforeData = Json::object();
				if (compareSerializedState) SaveData(beforeData);
				const auto runtimePositions = shape.mesh.positions;
				const size_t runtimePositionCount = shape.mesh.positionCount;
				const auto runtimeIndices = shape.mesh.indices;
				const size_t runtimeIndexCount = shape.mesh.indexCount;

				enabled = json.value("enabled", enabled);

				if (json.contains("bodyMode"))
				{
					const int mode = json.value("bodyMode", static_cast<int>(bodyMode));
					bodyMode = static_cast<ColliderBodyMode>(std::clamp(mode, 0, 3));
				}
				else
				{
					isTrigger = json.value("isTrigger", isTrigger);
					bodyMode = isTrigger ? ColliderBodyMode::Trigger : ColliderBodyMode::Static;
				}
				isTrigger = (bodyMode == ColliderBodyMode::Trigger);

				group = static_cast<Physics::CollisionGroup>(json.value("group", static_cast<uint16_t>(group)));
				mask = static_cast<Physics::CollisionGroup>(json.value("mask", static_cast<uint16_t>(mask)));
				typeMask = json.value("typeMask", typeMask);
				emitNodeCollisionEvents = json.value("emitNodeCollisionEvents", emitNodeCollisionEvents);
				nodeEventTargetTypeMask = json.value("nodeEventTargetTypeMask", nodeEventTargetTypeMask);
				nodeEventRepeatHit = json.value("nodeEventRepeatHit", nodeEventRepeatHit);
				nodeEventName = json.value("nodeEventName", nodeEventName);
				allowDynamicMeshCollider = json.value("allowDynamicMeshCollider", allowDynamicMeshCollider);
				meshFollowAnimation = json.value("meshFollowAnimation", meshFollowAnimation);
				meshAnimationMaxParts = json.value("meshAnimationMaxParts", meshAnimationMaxParts);
				meshAnimationMinBoneWeight = json.value("meshAnimationMinBoneWeight", meshAnimationMinBoneWeight);
				createContactSensor = json.value("createContactSensor", createContactSensor);
				mass = json.value("mass", mass);
				friction = json.value("friction", friction);
				restitution = json.value("restitution", restitution);
				linearDamping = json.value("linearDamping", linearDamping);
				angularDamping = json.value("angularDamping", angularDamping);
				lockMoveX = json.value("lockMoveX", lockMoveX);
				lockMoveY = json.value("lockMoveY", lockMoveY);
				lockMoveZ = json.value("lockMoveZ", lockMoveZ);
				lockRotX = json.value("lockRotX", lockRotX);
				lockRotY = json.value("lockRotY", lockRotY);
				lockRotZ = json.value("lockRotZ", lockRotZ);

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
					if (s.contains("planeNormal") && s["planeNormal"].is_array() && s["planeNormal"].size() >= 3)
					{
						shape.planeNormal.x = s["planeNormal"][0].get<float>();
						shape.planeNormal.y = s["planeNormal"][1].get<float>();
						shape.planeNormal.z = s["planeNormal"][2].get<float>();
					}
					shape.planeConstant = s.value("planeConstant", shape.planeConstant);
					shape.mesh.useGImpact = s.value("useGImpact", false);
					shape.mesh.positions = nullptr;
					shape.mesh.positionCount = 0;
					shape.mesh.indices = nullptr;
					shape.mesh.indexCount = 0;
				}

				SanitizeValues();
				bool serializedChanged = true;
				if (compareSerializedState)
				{
					Json afterData = Json::object();
					SaveData(afterData);
					serializedChanged = (afterData != beforeData);
				}
				if (serializedChanged)
				{
					++version;
					if (version == 0) version = 1;
				}
				else
				{
					// 同じserialized設定の再LoadではRuntime側が差し込んだModel mesh viewを
					// 失わない。これにより次の静的Collider同期でも再抽出を避けられる。
					shape.mesh.positions = runtimePositions;
					shape.mesh.positionCount = runtimePositionCount;
					shape.mesh.indices = runtimeIndices;
					shape.mesh.indexCount = runtimeIndexCount;
				}
				serializedStateLoaded = true;
				uiShapeDraft = shape;
				uiShapeDraftValid = true;
			}
}


namespace
{
	// 押されたら action を実行して true。プリセットボタン用。
	template <class Action>
	bool ColliderPresetButton(const char* label, Action&& action)
	{
		if (!ImGui::Button(label)) return false;
		action();
		return true;
	}
}

namespace ECS
{
	void cmp_Collider::ExposeToEditor()
	{
		bool rebuild = false;

#if USE_BULLET_PHYSICS
		ImGui::TextUnformatted("物理バックエンド: Bullet 有効");
#else
		ImGui::TextUnformatted("物理バックエンド: 無効  [USE_BULLET_PHYSICS=0]");
#endif

		rebuild |= ImGui::Checkbox("有効", &enabled);
		EditorCollider_Presets(rebuild);
		EditorCollider_BodyMode(rebuild);

		ImGui::SeparatorText("形状と大きさ");
		DrawShapeEditor(rebuild);
		EditorCollider_Physics(rebuild);

		if (ImGui::TreeNode("NodeGraphイベント / イベント範囲"))
		{
			DrawNodeCollisionEventEditor(rebuild);
			ImGui::TreePop();
		}
		if (ImGui::TreeNode("詳細設定（必要な時だけ）"))
		{
			DrawCollisionFilterEditor(rebuild);
			ImGui::TreePop();
		}

		SanitizeValues();
		isTrigger = (bodyMode == ColliderBodyMode::Trigger);

		ImGui::Separator();
		ImGui::Text("現在: %s / Group:%u / Mask:0x%04X / 種類:0x%08X",
			BodyModeName(bodyMode),
			static_cast<unsigned>(static_cast<uint16_t>(group)),
			static_cast<unsigned>(static_cast<uint16_t>(mask)),
			static_cast<unsigned>(typeMask));
		ImGui::Text("バージョン: %u / 接触センサー: %s", version, createContactSensor ? "ON" : "OFF");
		ImGui::SeparatorText("実行時の状態");
		ImGui::Text("物理: %s", runtimeCreated ? "生成済み" : "未生成");
		ImGui::Text("モデル形状: %s", runtimeUsingModelShape ? "モデル形状を使用" : (runtimeWaitingForModelShape ? "モデル読込待ち" : "プリミティブ/未使用"));
		ImGui::TextWrapped("%s", runtimeStatus.c_str());

		if (rebuild) ++version;
	}

	// よく使う組み合わせを1クリックで設定する。
	void cmp_Collider::EditorCollider_Presets(bool& rebuild)
	{
		using Physics::CollisionType;
		using Physics::ShapeDesc;
		ImGui::SeparatorText("かんたん設定");
		ImGui::TextWrapped("迷ったら下のプリセットを使ってください。落下させたい物体は「落下する箱」か「落下するカプセル」、床や壁は「床・壁」を選びます。");
		rebuild |= ColliderPresetButton("当たり判定だけ", [&] { ApplyTriggerPreset(CollisionType::Sensor, ShapeDesc::MakeBox(0.5f, 0.5f, 0.5f)); });
		ImGui::SameLine();
		rebuild |= ColliderPresetButton("床・壁", [&] { ApplyStaticPreset(CollisionType::Ground, ShapeDesc::MakeBox(5.0f, 0.25f, 5.0f)); });
		rebuild |= ColliderPresetButton("落下する箱", [&] { ApplyDynamicPreset(CollisionType::Default, ShapeDesc::MakeBox(0.5f, 0.5f, 0.5f)); });
		ImGui::SameLine();
		rebuild |= ColliderPresetButton("落下するカプセル", [&] { ApplyDynamicPreset(CollisionType::Player, ShapeDesc::MakeCapsule(0.35f, 1.1f)); });
		rebuild |= ColliderPresetButton("プレイヤーカプセル", [&] { ApplyKinematicPreset(CollisionType::Player, ShapeDesc::MakeCapsule(0.35f, 1.1f)); });

		ImGui::SeparatorText("静的モデルメッシュプリセット");
		ImGui::TextWrapped("モデル形状を固定Colliderとして使います。用途に応じてGround / Bump / Sightを分けると、不要な判定と負荷を抑えられます。");
		rebuild |= ColliderPresetButton("Ground Surface Mesh", [&] { ApplyStaticModelMeshPreset(CollisionType::Ground); });
		ImGui::SameLine();
		rebuild |= ColliderPresetButton("Solid Wall Mesh", [&] { ApplyStaticModelMeshPreset(CollisionType::Bump); });
		rebuild |= ColliderPresetButton("Sight Occluder Mesh", [&] { ApplyStaticModelMeshPreset(CollisionType::Sight); });
		ImGui::SameLine();
		rebuild |= ColliderPresetButton("Ground + Bump + Sight Terrain", [&]
		{
			const uint32_t terrainMask =
				static_cast<uint32_t>(CollisionType::Ground) |
				static_cast<uint32_t>(CollisionType::Bump) |
				static_cast<uint32_t>(CollisionType::Sight);
			ApplyStaticPreset(static_cast<CollisionType>(terrainMask), MakeModelMeshShape(false));
		});
		ImGui::TextDisabled("Ground=接地、Bump=移動阻止、Sight=視線遮蔽を同じStatic TriMeshへ設定します。");
		rebuild |= ColliderPresetButton("判定なし（描画だけ）", [&] { enabled = false; });
	}

	// 用途 (Trigger / 固定 / 動的 / 手動移動)。
	void cmp_Collider::EditorCollider_BodyMode(bool& rebuild)
	{
		ImGui::Spacing();
		int mode = static_cast<int>(bodyMode);
		const char* modeNames[] = { "当たり判定だけ", "固定物理（床・壁）", "動的物理（重力で落ちる）", "手動移動物理" };
		if (ImGui::Combo("用途", &mode, modeNames, IM_ARRAYSIZE(modeNames)))
		{
			bodyMode = static_cast<ColliderBodyMode>(std::clamp(mode, 0, 3));
			isTrigger = (bodyMode == ColliderBodyMode::Trigger);
			ApplyDefaultGroupForMode();
			rebuild = true;
		}

		if (bodyMode == ColliderBodyMode::Trigger)
			ImGui::TextDisabled("Bulletの押し返し・落下はしません。Player側のCharacter Collision FilterでTriggerをONにすると、プレイヤー移動はここで止まれます。");
		else if (bodyMode == ColliderBodyMode::Dynamic)
			ImGui::TextDisabled("重力で落ちます。床・壁になる相手にも Collider を付けて「固定物理」にしてください。");
		else
			ImGui::TextDisabled("重力では落ちません。Dynamic の物体を受け止める側に使います。");
	}

	// 押し返しのある Body だけの設定 (接触イベント・質量・摩擦・軸ロック)。
	void cmp_Collider::EditorCollider_Physics(bool& rebuild)
	{
		if (bodyMode == ColliderBodyMode::Trigger) return;

		rebuild |= ImGui::Checkbox("接触イベント用Triggerも作る", &createContactSensor);
		ImGui::TextDisabled("床・壁メッシュではOFF推奨。ONはContactColorChangeなど接触イベントが必要な時だけ使います。");

		ImGui::SeparatorText("物理設定");
		if (bodyMode == ColliderBodyMode::Dynamic)
			rebuild |= ImGui::DragFloat("重さ", &mass, 0.05f, 0.01f, 1000.0f, "%.2f");
		else
			ImGui::TextDisabled("固定/手動移動物体は質量0として扱います。");
		rebuild |= ImGui::SliderFloat("摩擦", &friction, 0.0f, 2.0f, "%.2f");
		rebuild |= ImGui::SliderFloat("跳ね返り", &restitution, 0.0f, 1.0f, "%.2f");
		rebuild |= ImGui::SliderFloat("移動減衰", &linearDamping, 0.0f, 1.0f, "%.2f");
		rebuild |= ImGui::SliderFloat("回転減衰", &angularDamping, 0.0f, 1.0f, "%.2f");

		if (ImGui::TreeNode("軸ロック"))
		{
			rebuild |= ImGui::Checkbox("移動X固定", &lockMoveX); ImGui::SameLine();
			rebuild |= ImGui::Checkbox("移動Y固定", &lockMoveY); ImGui::SameLine();
			rebuild |= ImGui::Checkbox("移動Z固定", &lockMoveZ);
			rebuild |= ImGui::Checkbox("回転X固定", &lockRotX); ImGui::SameLine();
			rebuild |= ImGui::Checkbox("回転Y固定", &lockRotY); ImGui::SameLine();
			rebuild |= ImGui::Checkbox("回転Z固定", &lockRotZ);
			ImGui::TreePop();
		}
	}
}


namespace ECS
{
	void cmp_Collider::DrawShapeEditor(bool& rebuild)
	{
		const char* kShapeNames[] = {
			"球", "箱", "カプセル(Y)", "円柱(Y)", "円すい(Y)", "無限平面", "メッシュ", "凸包"
		};

		int cur = static_cast<int>(shape.type);
		cur = std::clamp(cur, 0, static_cast<int>(IM_ARRAYSIZE(kShapeNames)) - 1);
		if (ImGui::Combo("形状", &cur, kShapeNames, IM_ARRAYSIZE(kShapeNames)))
		{
			shape.type = static_cast<Physics::ShapeType>(cur);
			uiShapeDraft = shape;
			uiShapeDraftValid = true;
			rebuild = true;
		}

		// ドラッグ中は下書きへ書き、確定値 (shape) は正規化してから反映する。
		if (!uiShapeDraftValid || !ImGui::IsAnyItemActive())
		{
			uiShapeDraft = shape;
			uiShapeDraftValid = true;
		}
		const auto applyDraft = [&]()
		{
			SanitizeShape(uiShapeDraft);
			shape = uiShapeDraft;
			rebuild = true;
		};

		switch (shape.type)
		{
		case Physics::ShapeType::Sphere:
			DrawPrimitiveSizeButtons(rebuild);
			if (ImGui::DragFloat("半径", &uiShapeDraft.radius, 0.01f, 0.001f, 100000.0f)) applyDraft();
			ImGui::Text("直径: %.3f", shape.radius * 2.0f);
			break;
		case Physics::ShapeType::Box:
			DrawPrimitiveSizeButtons(rebuild);
			if (ImGui::DragFloat3("半サイズ", &uiShapeDraft.halfExtents.x, 0.01f, 0.001f, 100000.0f)) applyDraft();
			ImGui::Text("全サイズ: %.3f / %.3f / %.3f", shape.halfExtents.x * 2.0f, shape.halfExtents.y * 2.0f, shape.halfExtents.z * 2.0f);
			break;
		case Physics::ShapeType::Capsule:
		case Physics::ShapeType::CylinderY:
		case Physics::ShapeType::ConeY:
			DrawPrimitiveSizeButtons(rebuild);
			if (ImGui::DragFloat("半径", &uiShapeDraft.radius, 0.01f, 0.001f, 100000.0f)) applyDraft();
			if (ImGui::DragFloat("高さ", &uiShapeDraft.height, 0.01f, 0.001f, 100000.0f)) applyDraft();
			break;
		case Physics::ShapeType::Plane:
			if (ImGui::DragFloat3("法線", &uiShapeDraft.planeNormal.x, 0.01f)) applyDraft();
			if (ImGui::DragFloat("距離", &uiShapeDraft.planeConstant, 0.01f, -100000.0f, 100000.0f)) applyDraft();
			break;
		case Physics::ShapeType::TriMesh:
			DrawTriMeshShapeOptions(rebuild);
			break;
		case Physics::ShapeType::ConvexHull:
			ImGui::TextWrapped("同じEntityの ModelRenderer に設定されているモデル頂点から、凸包コライダーを作ります。");
			ImGui::TextDisabled("モデルの外形を包む形になります。Dynamic物理やキャラクターの近似に向いています。");
			break;
		default:
			ImGui::TextDisabled("この形状はこの画面では直接編集しません。");
			break;
		}
		if (shape.type == Physics::ShapeType::TriMesh || shape.type == Physics::ShapeType::ConvexHull) DrawMeshAnimationFollowOptions(rebuild);
		ImGui::TextDisabled("実際の大きさは Transform の Scale も掛かります。");
	}

	// 単純形状の大きさを 小 / 標準 / 大 にそろえる。
	void cmp_Collider::DrawPrimitiveSizeButtons(bool& rebuild)
	{
		struct SizePreset { const char* label; float radius; float height; float halfExtent; };
		static const SizePreset kSizes[] = { { "小", 0.35f, 1.0f, 0.35f }, { "標準", 0.5f, 1.0f, 0.5f }, { "大", 1.0f, 2.0f, 1.0f } };
		for (size_t i = 0; i < std::size(kSizes); ++i)
		{
			if (i > 0) ImGui::SameLine();
			const SizePreset& size = kSizes[i];
			if (!ImGui::SmallButton(size.label)) continue;
			shape.radius = size.radius;
			shape.height = size.height;
			shape.halfExtents = { size.halfExtent, size.halfExtent, size.halfExtent };
			uiShapeDraft = shape;
			rebuild = true;
		}
	}

	void cmp_Collider::DrawTriMeshShapeOptions(bool& rebuild)
	{
		ImGui::TextWrapped("同じEntityの ModelRenderer に設定されているモデル頂点から、三角形メッシュコライダーを作ります。");
		ImGui::TextDisabled("Staticの床・壁・背景は正確なTriMeshを使います。Triggerは押し返しを持たないので、物理的に止めたい床・壁は用途を『固定物理』にしてください。");
		rebuild |= ImGui::Checkbox("StaticでもGImpactを使う", &shape.mesh.useGImpact);
		if (bodyMode == ColliderBodyMode::Dynamic || bodyMode == ColliderBodyMode::Kinematic)
		{
			ImGui::SeparatorText("動的メッシュ安全設定");
			ImGui::TextWrapped("FPS安定のため、動く物体のTriMesh本体は通常ConvexHullを優先します。ConvexHull生成に失敗した場合は、すり抜け防止でGImpactへフォールバックします。");
			rebuild |= ImGui::Checkbox("精密: Dynamic/KinematicでもGImpactメッシュを使う", &allowDynamicMeshCollider);
			ImGui::TextDisabled(allowDynamicMeshCollider
				? "現在: 本体もGImpact。複雑なモデルではPhysicsStepMsが跳ねやすくなります。"
				: "現在: 本体はConvexHull優先。失敗時だけGImpactへ戻します。");
		}
		else if (bodyMode == ColliderBodyMode::Trigger)
		{
			ImGui::TextDisabled("現在: Trigger用のメッシュ判定です。接触検出のみで、押し返し・落下停止はしません。");
		}
	}

	void cmp_Collider::DrawMeshAnimationFollowOptions(bool& rebuild)
	{
		ImGui::SeparatorText("アニメーションへの追従");
		ImGui::TextWrapped("OFFのままだと、モデルをアニメーションさせても当たり判定は素の（アニメーション前の）形のまま動きません。"
			"ONにすると、ノード / ボーンごとの凸包を並べた形状を作り、毎フレーム各パーツの姿勢を今のポーズへ合わせます。");
		rebuild |= ImGui::Checkbox("アニメーションに追従させる", &meshFollowAnimation);
		if (meshFollowAnimation)
		{
			rebuild |= ImGui::DragInt("パーツ数の上限", &meshAnimationMaxParts, 1.0f, 1, 256);
			rebuild |= ImGui::SliderFloat("ボーン重みのしきい値", &meshAnimationMinBoneWeight, 0.0f, 0.95f, "%.2f");
			ImGui::TextDisabled("しきい値を下げるほど関節まわりで凸包が重なり、隙間が減る代わりにパーツが太くなります。");
			ImGui::TextDisabled("ボーン単位の凸包なので、三角形どおりの厳密な表面にはなりません。");
			ImGui::TextDisabled("Transform の Scale は等方（X=Y=Z）にしてください。非等方だと回転したパーツに"
				"shear が要るため、Bulletの形状では表せず判定が見た目からずれます。");
			if (runtimeFollowingAnimation)
			{
				ImGui::Text("追従中: %d パーツ", runtimeAnimationPartCount);
				if (runtimeAnimationNonUniformScale)
				{
					ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.35f, 1.0f), "Transform の Scale が非等方です。判定が見た目からずれます。");
				}
				if (runtimeAnimationDroppedParts > 0)
				{
					ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.30f, 1.0f),
						"上限を超えて %d パーツを捨てました。上限を上げてください。", runtimeAnimationDroppedParts);
				}
			}
		}
		ImGui::TextDisabled("注意: ModelRendererが無い/モデル頂点がまだ読めない場合は、箱に戻さず生成待ちにします。");
	}
}


namespace ECS
{
	void cmp_Collider::DrawTypeMaskButtons(const char* suffix, uint32_t& value, bool& changed)
	{
				if (ImGui::SmallButton((std::string("全部##") + suffix).c_str())) { value = static_cast<uint32_t>(Physics::CollisionType::All); changed = true; }
				ImGui::SameLine();
				if (ImGui::SmallButton((std::string("Player##") + suffix).c_str())) { value = static_cast<uint32_t>(Physics::CollisionType::Player); changed = true; }
				ImGui::SameLine();
				if (ImGui::SmallButton((std::string("Event##") + suffix).c_str())) { value = static_cast<uint32_t>(Physics::CollisionType::Event); changed = true; }
				ImGui::SameLine();
				if (ImGui::SmallButton((std::string("Sensor##") + suffix).c_str())) { value = static_cast<uint32_t>(Physics::CollisionType::Sensor); changed = true; }

				auto drawType = [&](const char* label, Physics::CollisionType bit)
				{
					const uint32_t b = static_cast<uint32_t>(bit);
					bool on = (value & b) != 0u;
					if (ImGui::Checkbox((std::string(label) + "##" + suffix).c_str(), &on))
					{
						value = on ? (value | b) : (value & ~b);
						changed = true;
					}
				};

				drawType("Default", Physics::CollisionType::Default);
				drawType("Ground", Physics::CollisionType::Ground);
				drawType("Bump", Physics::CollisionType::Bump);
				drawType("Damage", Physics::CollisionType::Damage);
				drawType("Sight", Physics::CollisionType::Sight);
				drawType("Event", Physics::CollisionType::Event);
				drawType("Player", Physics::CollisionType::Player);
				drawType("Enemy", Physics::CollisionType::Enemy);
				drawType("NPC", Physics::CollisionType::NPC);
				drawType("Item", Physics::CollisionType::Item);
				drawType("Sensor", Physics::CollisionType::Sensor);
				drawType("Camera", Physics::CollisionType::Camera);
			}
}


namespace ECS
{
	void cmp_Collider::DrawNodeCollisionEventEditor(bool& rebuild)
	{
				ImGui::TextWrapped("cmp_Colliderをイベント範囲として使う設定です。ONにすると、対象が重なった時にこのEntityのNodeGraphへ CollisionCue.Hit / HitEnd を送ります。");
				if (bodyMode != ColliderBodyMode::Trigger && !createContactSensor)
				{
					ImGui::TextDisabled("Trigger以外で使う場合は『接触イベント用Triggerも作る』をONにしてください。イベント範囲だけなら用途を『当たり判定だけ』にするのが軽いです。");
				}
				if (ImGui::Checkbox("このColliderからNodeGraphイベントを出す", &emitNodeCollisionEvents))
				{
					rebuild = true;
				}
				ImGui::InputText("イベント名", &nodeEventName);
				ImGui::Checkbox("同じ相手に連続Hit", &nodeEventRepeatHit);
				ImGui::Text("対象TypeMask: 0x%08X", static_cast<unsigned>(nodeEventTargetTypeMask));
				if (ImGui::Button("イベント範囲用: Playerを検出"))
				{
					emitNodeCollisionEvents = true;
					nodeEventName = "EventArea";
					nodeEventTargetTypeMask = static_cast<uint32_t>(Physics::CollisionType::Player);
					nodeEventRepeatHit = true;
					bodyMode = ColliderBodyMode::Trigger;
					isTrigger = true;
					group = Physics::CollisionGroup::Trigger;
					mask = Physics::CollisionGroup::All;
					typeMask = static_cast<uint32_t>(Physics::CollisionType::Event) | static_cast<uint32_t>(Physics::CollisionType::Default);
					rebuild = true;
				}
				ImGui::SeparatorText("Hit対象種類###Hit対象Type");
				DrawTypeMaskButtons("NodeEventTarget", nodeEventTargetTypeMask, rebuild);
			}
}


namespace ECS
{
	void cmp_Collider::DrawCollisionFilterEditor(bool& rebuild)
	{
				const char* kGroupNames[] = { "既定", "静的", "トリガー", "レイ" };
				Physics::CollisionGroup kGroups[] = {
					Physics::CollisionGroup::Default,
					Physics::CollisionGroup::Static,
					Physics::CollisionGroup::Trigger,
					Physics::CollisionGroup::Ray,
				};

				int groupIdx = 0;
				for (int i = 0; i < 4; ++i)
				{
					if (group == kGroups[i]) { groupIdx = i; break; }
				}
				if (ImGui::Combo("衝突グループ", &groupIdx, kGroupNames, 4))
				{
					group = kGroups[groupIdx];
					rebuild = true;
				}

				ImGui::TextUnformatted("衝突する相手");
				if (ImGui::SmallButton("すべて##Mask")) { mask = Physics::CollisionGroup::All; rebuild = true; }
				ImGui::SameLine();
				if (ImGui::SmallButton("なし##Mask")) { mask = static_cast<Physics::CollisionGroup>(0); rebuild = true; }
				ImGui::Indent();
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
					bool on = maskHas(kGroups[i]);
					if (ImGui::Checkbox(kGroupNames[i], &on))
					{
						maskSet(kGroups[i], on);
						rebuild = true;
					}
				}
				ImGui::Unindent();

				ImGui::Separator();
				ImGui::TextUnformatted("種類タグ");
				if (ImGui::SmallButton("全部##TypeMask")) { typeMask = static_cast<uint32_t>(Physics::CollisionType::All); rebuild = true; }
				ImGui::SameLine();
				if (ImGui::SmallButton("ゲーム用セット"))
				{
					typeMask = static_cast<uint32_t>(Physics::CollisionType::Player)
						| static_cast<uint32_t>(Physics::CollisionType::Enemy)
						| static_cast<uint32_t>(Physics::CollisionType::NPC)
						| static_cast<uint32_t>(Physics::CollisionType::Item)
						| static_cast<uint32_t>(Physics::CollisionType::Sensor);
					rebuild = true;
				}

				auto drawType = [&](const char* label, Physics::CollisionType bit)
				{
					const uint32_t b = static_cast<uint32_t>(bit);
					bool on = (typeMask & b) != 0u;
					if (ImGui::Checkbox(label, &on))
					{
						typeMask = on ? (typeMask | b) : (typeMask & ~b);
						rebuild = true;
					}
				};

				drawType("Default", Physics::CollisionType::Default);
				drawType("Ground", Physics::CollisionType::Ground);
				drawType("Damage", Physics::CollisionType::Damage);
				drawType("Event", Physics::CollisionType::Event);
				drawType("Player", Physics::CollisionType::Player);
				drawType("Enemy", Physics::CollisionType::Enemy);
				drawType("NPC", Physics::CollisionType::NPC);
				drawType("Item", Physics::CollisionType::Item);
				drawType("Sensor", Physics::CollisionType::Sensor);
				drawType("Camera", Physics::CollisionType::Camera);
			}
}
