#include "Pch.h"
#include "GameObject.h"


namespace
{
	static Math::Vector3 JsonToVec3(const Json& j, const Math::Vector3& def)
	{
		if (!j.is_array() || j.size() < 3) return def;
		return Math::Vector3(
			j[0].get<float>(),
			j[1].get<float>(),
			j[2].get<float>()
		);
	}

	static Json Vec4ToJson(const Math::Vector4& v)
	{
		return Json::array({ v.x, v.y, v.z, v.w });
	}

	static Math::Vector4 JsonToVec4(const Json& j, const Math::Vector4& def)
	{
		if (!j.is_array() || j.size() < 4) return def;
		return Math::Vector4(
			j[0].get<float>(),
			j[1].get<float>(),
			j[2].get<float>(),
			j[3].get<float>()
		);
	}

	// SimpleMath::Matrix を 16 要素の配列として保存・復元する。
	static Json MatToJson(const DirectX::SimpleMath::Matrix& m)
	{
		return Json::array({
			m._11, m._12, m._13, m._14,
			m._21, m._22, m._23, m._24,
			m._31, m._32, m._33, m._34,
			m._41, m._42, m._43, m._44
			});
	}

	static DirectX::SimpleMath::Matrix JsonToMat(const Json& j, const DirectX::SimpleMath::Matrix& def)
	{
		if (!j.is_array() || j.size() < 16) return def;
		DirectX::SimpleMath::Matrix m;
		m._11 = j[0].get<float>();  m._12 = j[1].get<float>();  m._13 = j[2].get<float>();  m._14 = j[3].get<float>();
		m._21 = j[4].get<float>();  m._22 = j[5].get<float>();  m._23 = j[6].get<float>();  m._24 = j[7].get<float>();
		m._31 = j[8].get<float>();  m._32 = j[9].get<float>();  m._33 = j[10].get<float>(); m._34 = j[11].get<float>();
		m._41 = j[12].get<float>(); m._42 = j[13].get<float>(); m._43 = j[14].get<float>(); m._44 = j[15].get<float>();
		return m;
	}
}

void GameObject::SaveData(Json& json)
{
	// GameObject の基本データを保存する。派生クラスは必要に応じて追加保存する。
	Json t;
	t["position"] = Json::array({
		Transform::StableLinearJsonNumber(m_transform.position.x),
		Transform::StableLinearJsonNumber(m_transform.position.y),
		Transform::StableLinearJsonNumber(m_transform.position.z) });
	t["rotation"] = Json::array({
		Transform::StableRotationJsonNumber(m_transform.rotation.x),
		Transform::StableRotationJsonNumber(m_transform.rotation.y),
		Transform::StableRotationJsonNumber(m_transform.rotation.z) });
	t["scale"] = Json::array({
		Transform::StableLinearJsonNumber(m_transform.scale.x),
		Transform::StableLinearJsonNumber(m_transform.scale.y),
		Transform::StableLinearJsonNumber(m_transform.scale.z) });
	t["matrixMode"] = m_transform.matrixMode;

	if (m_transform.matrixMode)
	{
		t["localMatrix"] = MatToJson(m_transform.GetLocalMatrixSM());
	}

	json["transform"] = std::move(t);
	json["color"] = Vec4ToJson(m_color);
	json["drawPhase"] = static_cast<int>(m_drawPhase);
	json["updateMask"] = m_updateMask;
}

void GameObject::LoadData(Json& json)
{
	// GameObject の基本データを読み込む。派生クラスは必要に応じて追加読み込みする。
	if (json.contains("transform"))
	{
		const auto& t = json["transform"];

		m_transform.position = JsonToVec3(t.value("position", Json()), m_transform.position);
		m_transform.rotation = JsonToVec3(t.value("rotation", Json()), m_transform.rotation);
		m_transform.scale = JsonToVec3(t.value("scale", Json()), m_transform.scale);

		const bool mode = t.value("matrixMode", false);
		if (mode)
		{
			const auto mat = JsonToMat(t.value("localMatrix", Json()), m_transform.GetLocalMatrixSM());
			m_transform.SetLocalMatrix(mat); // matrixMode = true に切り替わる。
		}
		else
		{
			m_transform.matrixMode = false;
			m_transform.MarkDirty();
		}
	}

	if (json.contains("color"))
	{
		m_color = JsonToVec4(json["color"], m_color);
	}

	if (json.contains("drawPhase"))
	{
		m_drawPhase = static_cast<DrawPhase3D>(json.value("drawPhase", static_cast<int>(m_drawPhase)));
	}

	m_updateMask = json.value("updateMask", m_updateMask);
	m_runtimeUpdateStopMask = ECS::SystemPhaseMask_None;
	m_globalUpdateRunMask = ECS::SystemPhaseMask_None;
}




bool GameObject::EditorRaycast(const DirectX::XMFLOAT3& rayOrigin,
	const DirectX::XMFLOAT3& rayDirection, float& outDistance) const
{
	(void)rayOrigin;
	(void)rayDirection;
	(void)outDistance;
	return false;
}

bool GameObject::EditorHitTest2D(const DirectX::XMFLOAT2& gamePoint) const
{
	(void)gamePoint;
	return false;
}

void GameObject::ExposeToEditor() {
	if (ImGui::CollapsingHeader("更新制御###Update Control", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Indent();
		bool pre = ShouldRunPhase(ECS::SystemPhase::PreUpdate);
		bool upd = ShouldRunPhase(ECS::SystemPhase::Update);
		bool post = ShouldRunPhase(ECS::SystemPhase::PostUpdate);
		auto& sceneManager = SceneManager::Instance();
		if (ImGui::Checkbox("事前更新###PreUpdate", &pre)) { if (pre) sceneManager.ResumeGameObject(this, ECS::PhaseBit(ECS::SystemPhase::PreUpdate)); else sceneManager.StopGameObject(this, ECS::PhaseBit(ECS::SystemPhase::PreUpdate)); }
		ImGui::SameLine();
		if (ImGui::Checkbox("更新###Update", &upd)) { if (upd) sceneManager.ResumeGameObject(this, ECS::PhaseBit(ECS::SystemPhase::Update)); else sceneManager.StopGameObject(this, ECS::PhaseBit(ECS::SystemPhase::Update)); }
		ImGui::SameLine();
		if (ImGui::Checkbox("後処理更新###PostUpdate", &post)) { if (post) sceneManager.ResumeGameObject(this, ECS::PhaseBit(ECS::SystemPhase::PostUpdate)); else sceneManager.StopGameObject(this, ECS::PhaseBit(ECS::SystemPhase::PostUpdate)); }
		if (ImGui::SmallButton("すべての更新フェーズを停止###Stop All Update Phases")) sceneManager.StopGameObject(this);
		ImGui::SameLine();
		if (ImGui::SmallButton("すべての更新フェーズを再開###Resume All Update Phases")) sceneManager.ResumeGameObject(this);
		const BaseScene* currentScene = sceneManager.GetCurrentScene();
		if (currentScene && currentScene->GetGloballyStoppedUpdatePhases() != ECS::SystemPhaseMask_None)
		{
			ImGui::TextDisabled("Scene一括停止中です。Resumeしたフェーズだけ例外として動作します。");
		}
		ImGui::Unindent();
	}

	if (ImGui::CollapsingHeader("変換###Transform", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Indent();

		if (m_transform.parent)
		{
			// 親付き GameObject は World TRS を表示する。
			// ReparentKeepWorld() が内部 Local を逆算しても、Inspector の数値基準は変えない。
			Transform editorWorld;
			editorWorld.SetLocalMatrix(m_transform.GetWorldMatrixSM());

			Math::Vector3 worldPosition = editorWorld.position;
			Math::Vector3 worldRotationDeg = editorWorld.GetRotationDegrees360();
			Math::Vector3 worldScale = editorWorld.scale;

			ImGui::TextDisabled("親があるため、Transformの値はワールド座標で表示します。");

			bool transformChanged = false;
			transformChanged |= ImGui::DragFloat3("位置###Position", &worldPosition.x, 0.1f);
			if (ImGui::DragFloat3("回転（度・0〜360）###Rotation (deg 0-360)", &worldRotationDeg.x, 0.1f, 0.0f, 0.0f, "%.2f"))
			{
				worldRotationDeg.x = Transform::NormalizeDegrees360(worldRotationDeg.x);
				worldRotationDeg.y = Transform::NormalizeDegrees360(worldRotationDeg.y);
				worldRotationDeg.z = Transform::NormalizeDegrees360(worldRotationDeg.z);
				transformChanged = true;
			}
			transformChanged |= ImGui::DragFloat3("拡大率###Scale", &worldScale.x, 0.1f);

			if (transformChanged)
			{
				Transform desiredWorldTransform;
				desiredWorldTransform.position = worldPosition;
				desiredWorldTransform.scale = worldScale;
				desiredWorldTransform.SetRotationDegrees360(worldRotationDeg);
				desiredWorldTransform.matrixMode = false;
				desiredWorldTransform.MarkDirty();

				// 親の Scale / Rotation を含む逆変換結果を TRS に戻さず Matrix のまま保持する。
				// public TRS への既存コードの直接書き込みは Transform 側で検出される。
				m_transform.SetWorldMatrix(desiredWorldTransform.GetLocalMatrixSM());
				m_transform.MarkDirty();
			}
		}
		else
		{
			bool transformChanged = false;
			transformChanged |= ImGui::DragFloat3("位置###Position", &m_transform.position.x, 0.1f);

			Math::Vector3 rotationDeg = m_transform.GetRotationDegrees360();
			if (ImGui::DragFloat3("回転（度・0〜360）###Rotation (deg 0-360)", &rotationDeg.x, 0.1f, 0.0f, 0.0f, "%.2f"))
			{
				rotationDeg.x = Transform::NormalizeDegrees360(rotationDeg.x);
				rotationDeg.y = Transform::NormalizeDegrees360(rotationDeg.y);
				rotationDeg.z = Transform::NormalizeDegrees360(rotationDeg.z);
				m_transform.SetRotationDegrees360(rotationDeg);
				transformChanged = true;
			}

			transformChanged |= ImGui::DragFloat3("拡大率###Scale", &m_transform.scale.x, 0.1f);
			if (transformChanged)
			{
				m_transform.matrixMode = false;
				m_transform.MarkDirty();
			}
		}

		ImGui::Unindent();
	}

	if (ImGui::CollapsingHeader("外観###Appearance", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Indent();
		ImGui::ColorEdit4("色###Color", &m_color.x);

		ImGui::Unindent();
	}

	if (ImGui::CollapsingHeader("描画フェーズ###Draw Phase", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Indent();
		const auto phases = magic_enum::enum_values<DrawPhase3D>();
		const auto names = magic_enum::enum_names<DrawPhase3D>();
		int currentPhase = static_cast<int>(m_drawPhase);
		std::vector<const char*> items;
		for (auto& n : names) items.push_back(n.data());

		for (size_t i = 0; i < phases.size(); ++i) {
			bool checked = (m_drawPhase & phases[i]) != DrawPhase3D::None;
			if (ImGui::Checkbox(items[i], &checked)) {
				if (checked) m_drawPhase |= phases[i];
				else m_drawPhase = static_cast<DrawPhase3D>(static_cast<int>(m_drawPhase) & ~static_cast<int>(phases[i]));
			}
		}
		ImGui::Unindent();
	}


}
