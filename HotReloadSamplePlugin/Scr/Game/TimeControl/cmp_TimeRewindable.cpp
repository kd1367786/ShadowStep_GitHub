#include "Pch.h"
#include "Scr/Game/TimeControl/cmp_TimeRewindable.h"

#include "Framework/ECS/Components/Move/TransformComponent.h"


// ---- エディタ表示・保存/読込 ----

void ECS::cmp_TimeRewindable::SaveData(Json& json) const
{
	json["enabled"] = enabled;
	json["rewindSource"] = std::clamp(rewindSource, 0, 1);
	json["recordTransform"] = recordTransform;
	json["recordPlayerRuntime"] = recordPlayerRuntime;
	json["recordRigidBodyVelocity"] = recordRigidBodyVelocity;
	json["recordGimmickRuntime"] = recordGimmickRuntime;
	json["recordAnimation"] = recordAnimation;
	json["presetRelativeToRewindStart"] = presetRelativeToRewindStart;
	json["presetAffectPosition"] = presetAffectPosition;
	json["presetAffectRotation"] = presetAffectRotation;
	json["presetAffectScale"] = presetAffectScale;
	json["presetPosition"] = Json::array({ presetPosition.x, presetPosition.y, presetPosition.z });
	json["presetRotationDegrees"] = Json::array({ presetRotationDegrees.x, presetRotationDegrees.y, presetRotationDegrees.z });
	json["presetScale"] = Json::array({ presetScale.x, presetScale.y, presetScale.z });
	json["presetDurationSeconds"] = presetDurationSeconds;
	json["presetEase"] = std::clamp(presetEase, 0, 2);
	json["presetZeroRigidBodyVelocity"] = presetZeroRigidBodyVelocity;
}

void ECS::cmp_TimeRewindable::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	rewindSource = json.value("rewindSource", rewindSource);
	recordTransform = json.value("recordTransform", recordTransform);
	recordPlayerRuntime = json.value("recordPlayerRuntime", recordPlayerRuntime);
	recordRigidBodyVelocity = json.value("recordRigidBodyVelocity", recordRigidBodyVelocity);
	recordGimmickRuntime = json.value("recordGimmickRuntime", recordGimmickRuntime);
	recordAnimation = json.value("recordAnimation", recordAnimation);
	presetRelativeToRewindStart = json.value("presetRelativeToRewindStart", presetRelativeToRewindStart);
	presetAffectPosition = json.value("presetAffectPosition", presetAffectPosition);
	presetAffectRotation = json.value("presetAffectRotation", presetAffectRotation);
	presetAffectScale = json.value("presetAffectScale", presetAffectScale);
	LoadVec3(json, "presetPosition", presetPosition);
	LoadVec3(json, "presetRotationDegrees", presetRotationDegrees);
	LoadVec3(json, "presetScale", presetScale);
	presetDurationSeconds = json.value("presetDurationSeconds", presetDurationSeconds);
	presetEase = json.value("presetEase", presetEase);
	presetZeroRigidBodyVelocity = json.value("presetZeroRigidBodyVelocity", presetZeroRigidBodyVelocity);
	Sanitize();
}

void ECS::cmp_TimeRewindable::ExposeToEditor()
{
	ImGui::Checkbox("有効", &enabled);
	const char* sourceItems[] = { "Recorded History / 実際の動きを記録", "Preset Motion / 事前設定した動き" };
	rewindSource = std::clamp(rewindSource, 0, 1);
	ImGui::Combo("巻き戻し方式", &rewindSource, sourceItems, IM_ARRAYSIZE(sourceItems));

	if (rewindSource == static_cast<int>(RewindSource::RecordedHistory))
	{
		ImGui::SeparatorText("記録した履歴");
		ImGui::Checkbox("Transformを記録", &recordTransform);
		ImGui::Checkbox("Player Runtimeも記録", &recordPlayerRuntime);
		ImGui::Checkbox("RigidBody速度も記録", &recordRigidBodyVelocity);
		ImGui::TextWrapped("実際にこのEntityが動いたTransformを固定Hzのリングバッファへ記録し、その履歴だけを逆再生します。Playerも自動対象にはなりません。戻したいPlayerへこのComponentを付け、必要な場合だけ Player Runtime をONにしてください。");

		ImGui::SeparatorText("敵 / ギミックの状態");
		ImGui::Checkbox("ギミックのRuntimeも記録", &recordGimmickRuntime);
		ImGui::SetItemTooltip("cmp_MovingWall の往復位相を巻き戻します。");
		ImGui::Checkbox("アニメーションも記録", &recordAnimation);
		ImGui::SetItemTooltip("ModelWorkの再生クリップと再生位置を巻き戻します。死亡・破壊モーションが逆再生されます。");
		ImGui::TextWrapped("対象のComponentが付いていないEntityでは、そのチェックは無視されます。付け忘れても余計な負荷にはなりません。");
	}
	else
	{
		ImGui::SeparatorText("プリセット Rewind 動き");
		ImGui::Checkbox("巻き戻し開始位置を基準にする", &presetRelativeToRewindStart);
		ImGui::TextWrapped(presetRelativeToRewindStart
			? "Position/Rotationは巻き戻し開始位置からのOffset、ScaleはMultiplierです。"
			: "Position/Rotation/ScaleをLocal Transformの絶対的な戻り先として使います。");

		ImGui::Checkbox("位置###Position", &presetAffectPosition);
		ImGui::SameLine();
		ImGui::Checkbox("回転###Rotation", &presetAffectRotation);
		ImGui::SameLine();
		ImGui::Checkbox("拡大率###Scale", &presetAffectScale);

		if (presetAffectPosition)
			ImGui::DragFloat3(presetRelativeToRewindStart ? "Position Offset" : "Target Position", &presetPosition.x, 0.05f);
		if (presetAffectRotation)
			ImGui::DragFloat3(presetRelativeToRewindStart ? "Rotation Offset (deg)" : "Target Rotation (deg)", &presetRotationDegrees.x, 0.5f);
		if (presetAffectScale)
			ImGui::DragFloat3(presetRelativeToRewindStart ? "Scale Multiplier" : "Target Scale", &presetScale.x, 0.01f);

		ImGui::DragFloat("所要時間###Duration", &presetDurationSeconds, 0.01f, 0.01f, 60.0f, "%.2f sec");
		const char* easeItems[] = { "線形", "滑らかな補間", "正弦補間" };
		ImGui::Combo("イージング###Ease", &presetEase, easeItems, IM_ARRAYSIZE(easeItems));
		ImGui::Checkbox("巻き戻し中はRigidBody速度を0にする", &presetZeroRigidBodyVelocity);
		ImGui::TextWrapped("時間を巻き戻し始めた瞬間のTransformから、ここで決めた戻り先まで逆行演出として補間します。履歴を記録しないため、動きが決まっているギミックに向いています。");
	}

	Sanitize();
}

namespace HRGen_cmp_TimeRewindable
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_TimeRewindable);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 1021;
	static constexpr ECS::Editor::ComponentCategory kCategory = ECS::Editor::ComponentCategory::Gameplay;

	static bool Has(ECS::World& w, ECS::Entity e) { return w.Has<ECS::cmp_TimeRewindable>(e); }
	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e)) w.Emplace<ECS::TransformComponent>(e);
		if (!w.Has<ECS::cmp_TimeRewindable>(e)) w.Emplace<ECS::cmp_TimeRewindable>(e);
	}
	static void Remove(ECS::World& w, ECS::Entity e) { w.Remove<ECS::cmp_TimeRewindable>(e); }
	static void Draw(ECS::World& w, ECS::Entity e) { if (auto* c = w.Get<ECS::cmp_TimeRewindable>(e)) c->ExposeToEditor(); }
	static bool Save(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_TimeRewindable>(e); if (!c) return false; c->SaveData(out); return true;
	}
	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_TimeRewindable>(e); if (!c) c = w.Emplace<ECS::cmp_TimeRewindable>(e); if (c) c->LoadData(in);
	}
}

void Register_cmp_TimeRewindable(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	const bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(host, cmp_TimeRewindable,
		HRGen_cmp_TimeRewindable::kCategory, HRGen_cmp_TimeRewindable::kOrder,
		&HRGen_cmp_TimeRewindable::Has, &HRGen_cmp_TimeRewindable::Add, &HRGen_cmp_TimeRewindable::Remove, &HRGen_cmp_TimeRewindable::Draw);
	ECS::ECSComponentFactory::Instance().RegisterRawOwned(HRGen_cmp_TimeRewindable::kTypeKey, HRGen_cmp_TimeRewindable::kOrder, ownerId,
		&HRGen_cmp_TimeRewindable::Has, &HRGen_cmp_TimeRewindable::Add, &HRGen_cmp_TimeRewindable::Save, &HRGen_cmp_TimeRewindable::Load);
	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_TimeRewindable::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_TimeRewindable::kTypeKey);
		host.Log(message.c_str());
	}
	(void)scene;
}
