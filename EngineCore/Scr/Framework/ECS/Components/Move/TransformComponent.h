#pragma once

#include <imgui.h>

#include "Framework/Core/Transform.h"
#include "Framework/ECS/ECSWorld.h"

#include "Framework/ECS/ECSComponentEditorRegistry.h"
#include "Framework/ECS/ECSComponentFactory.h"

namespace ECS
{
	// ECS用のTransformコンポーネント。
	//
	struct TransformComponent : public IComponent
	{
		TransformComponent() = default;

		TransformComponent(float x, float y, float z)
		{
			transform.position = { x, y, z };
			dirty = true;
		}

		Transform transform{};

		Math::Matrix world = Math::Matrix::Identity;

		Math::Matrix prevWorld = Math::Matrix::Identity;
		bool        hasPrevWorld = false;

		Entity parent{};
		bool   hasParent = false;

		bool dirty = true;

		void SaveData(Json& json) const override
		{
			json["position"] = Json::array({
				Transform::StableLinearJsonNumber(transform.position.x),
				Transform::StableLinearJsonNumber(transform.position.y),
				Transform::StableLinearJsonNumber(transform.position.z) });
			json["rotation"] = Json::array({
				Transform::StableRotationJsonNumber(transform.rotation.x),
				Transform::StableRotationJsonNumber(transform.rotation.y),
				Transform::StableRotationJsonNumber(transform.rotation.z) });
			json["scale"] = Json::array({
				Transform::StableLinearJsonNumber(transform.scale.x),
				Transform::StableLinearJsonNumber(transform.scale.y),
				Transform::StableLinearJsonNumber(transform.scale.z) });
			json["hasParent"] = hasParent;
			if (hasParent)
			{
				json["parent"] = {
					{ "index", parent.index },
					{ "generation", parent.generation }
				};
			}

			json["matrixMode"] = transform.matrixMode;
			if (transform.matrixMode)
			{
				const auto& m = transform.GetLocalMatrixSM();
				json["localMatrix"] = Json::array({
					m._11, m._12, m._13, m._14,
					m._21, m._22, m._23, m._24,
					m._31, m._32, m._33, m._34,
					m._41, m._42, m._43, m._44
					});
			}
		}

		void LoadData(const Json& json) override
		{
			auto loadVec3 = [&](const char* key, Math::Vector3& v)
				{
					if (!json.contains(key) || !json[key].is_array() || json[key].size() < 3) return;
					v.x = json[key][0].get<float>();
					v.y = json[key][1].get<float>();
					v.z = json[key][2].get<float>();
				};

			loadVec3("position", transform.position);
			loadVec3("rotation", transform.rotation);
			loadVec3("scale", transform.scale);

			hasParent = json.value("hasParent", false);
			if (hasParent && json.contains("parent") && json["parent"].is_object())
			{
				const auto& p = json["parent"];
				parent.index = p.value("index", parent.index);
				parent.generation = p.value("generation", parent.generation);
			}
			else
			{
				hasParent = false;
				parent = {};
			}

			const bool matrixMode = json.value("matrixMode", false);
			if (matrixMode && json.contains("localMatrix") && json["localMatrix"].is_array() && json["localMatrix"].size() >= 16)
			{
				const auto& a = json["localMatrix"];
				transform.SetLocalMatrix(DirectX::SimpleMath::Matrix(
					a[0].get<float>(), a[1].get<float>(), a[2].get<float>(), a[3].get<float>(),
					a[4].get<float>(), a[5].get<float>(), a[6].get<float>(), a[7].get<float>(),
					a[8].get<float>(), a[9].get<float>(), a[10].get<float>(), a[11].get<float>(),
					a[12].get<float>(), a[13].get<float>(), a[14].get<float>(), a[15].get<float>()));
			}
			else
			{
				transform.matrixMode = false;
				transform.hasMatrixModeTRSSnapshot = false;
			}

			world = Math::Matrix::Identity;
			prevWorld = Math::Matrix::Identity;
			hasPrevWorld = false;
			dirty = true;
			transform.MarkDirty();
		}

		void ExposeToEditor() override
		{
			bool changed = false;

			changed |= ImGui::DragFloat3("位置###Position", &transform.position.x, 0.1f);

			Math::Vector3 rotationDeg = transform.GetRotationDegrees360();
			if (ImGui::DragFloat3("回転（度・0〜360）###Rotation (deg 0-360)", &rotationDeg.x, 0.1f, 0.0f, 0.0f, "%.2f"))
			{
				rotationDeg.x = Transform::NormalizeDegrees360(rotationDeg.x);
				rotationDeg.y = Transform::NormalizeDegrees360(rotationDeg.y);
				rotationDeg.z = Transform::NormalizeDegrees360(rotationDeg.z);
				transform.SetRotationDegrees360(rotationDeg);
				changed = true;
			}

			changed |= ImGui::DragFloat3("拡大率###Scale", &transform.scale.x, 0.1f);

			if (changed)
			{
				transform.matrixMode = false;
				transform.MarkDirty();
				dirty = true;
			}

			ImGui::Separator();
			ImGui::Text("親あり: %s", hasParent ? "True" : "False");
			if (hasParent)
			{
				ImGui::Text("親Entity: (%u, %u)", parent.index, parent.generation);
			}
			ImGui::Text("更新待ち: %s", dirty ? "True" : "False");

			if (ImGui::TreeNode("行列###Matrices"))
			{
				ImGui::Text("ローカル行列（TRSから計算）:");
				const Math::Matrix localM = transform.GetLocalMatrixSM();
				for (int row = 0; row < 4; ++row)
				{
					ImGui::Text("%.3f %.3f %.3f %.3f", localM.m[row][0], localM.m[row][1], localM.m[row][2], localM.m[row][3]);
				}
				ImGui::Text("ワールド行列:");
				for (int row = 0; row < 4; ++row)
				{
					ImGui::Text("%.3f %.3f %.3f %.3f", world.m[row][0], world.m[row][1], world.m[row][2], world.m[row][3]);
				}
				ImGui::TreePop();
			}
		}

		// 親子関係がある Transform は Inspector 上では World TRS を表示・編集する。
		// 内部保存は従来通り Local TRS のため、親子付け/解除で見た目を維持しつつ
		// Inspector の Position / Rotation / Scale 数値が突然 Local 値へ変わらない。
		void ExposeToEditor(World& ecsWorld, Entity self)
		{
			const bool hasValidParent =
				hasParent &&
				parent.IsValid() &&
				parent != self &&
				ecsWorld.IsAlive(parent) &&
				ecsWorld.Has<TransformComponent>(parent);

			if (!hasValidParent)
			{
				ExposeToEditor();
				return;
			}

			auto buildFreshWorld = [&](auto&& recurse, Entity e, int depth) -> Math::Matrix
				{
					auto* current = ecsWorld.Get<TransformComponent>(e);
					if (!current) return Math::Matrix::Identity;

					const Math::Matrix local = current->transform.GetLocalMatrixSM();
					if (depth >= 64) return local;

					const bool currentHasValidParent =
						current->hasParent &&
						current->parent.IsValid() &&
						current->parent != e &&
						ecsWorld.IsAlive(current->parent) &&
						ecsWorld.Has<TransformComponent>(current->parent);

					if (!currentHasValidParent) return local;
					return local * recurse(recurse, current->parent, depth + 1);
				};

			const Math::Matrix currentWorld = buildFreshWorld(buildFreshWorld, self, 0);

			Transform editorWorld;
			editorWorld.SetLocalMatrix(currentWorld);

			Math::Vector3 worldPosition = editorWorld.position;
			Math::Vector3 worldRotationDeg = editorWorld.GetRotationDegrees360();
			Math::Vector3 worldScale = editorWorld.scale;

			ImGui::TextDisabled("親があるため、Transformの値はワールド座標で表示します。");

			bool changed = false;
			changed |= ImGui::DragFloat3("位置###Position", &worldPosition.x, 0.1f);

			if (ImGui::DragFloat3("回転（度・0〜360）###Rotation (deg 0-360)", &worldRotationDeg.x, 0.1f, 0.0f, 0.0f, "%.2f"))
			{
				worldRotationDeg.x = Transform::NormalizeDegrees360(worldRotationDeg.x);
				worldRotationDeg.y = Transform::NormalizeDegrees360(worldRotationDeg.y);
				worldRotationDeg.z = Transform::NormalizeDegrees360(worldRotationDeg.z);
				changed = true;
			}

			changed |= ImGui::DragFloat3("拡大率###Scale", &worldScale.x, 0.1f);

			if (changed)
			{
				Transform desiredWorldTransform;
				desiredWorldTransform.position = worldPosition;
				desiredWorldTransform.scale = worldScale;
				desiredWorldTransform.SetRotationDegrees360(worldRotationDeg);
				desiredWorldTransform.matrixMode = false;
				desiredWorldTransform.MarkDirty();

				const Math::Matrix desiredWorld = desiredWorldTransform.GetLocalMatrixSM();
				Math::Matrix parentWorld = buildFreshWorld(buildFreshWorld, parent, 0);
				parentWorld = parentWorld.Invert();

				// 親の非一様 Scale / Rotation があっても Local Matrix を TRS に再分解しない。
				// 既存 System が public TRS を直接変更した場合は Transform 側が自動で TRS モードへ戻す。
				transform.SetLocalMatrix(desiredWorld * parentWorld);
				transform.MarkDirty();

				world = desiredWorld;
				dirty = true;
			}

			ImGui::Separator();
			ImGui::Text("親あり: True");
			ImGui::Text("親Entity: (%u, %u)", parent.index, parent.generation);
			ImGui::Text("更新待ち: %s", dirty ? "True" : "False");

			if (ImGui::TreeNode("行列###Matrices"))
			{
				ImGui::Text("ローカル行列（内部値）:");
				const Math::Matrix localM = transform.GetLocalMatrixSM();
				for (int row = 0; row < 4; ++row)
				{
					ImGui::Text("%.3f %.3f %.3f %.3f", localM.m[row][0], localM.m[row][1], localM.m[row][2], localM.m[row][3]);
				}

				const Math::Matrix worldM = buildFreshWorld(buildFreshWorld, self, 0);
				ImGui::Text("ワールド行列:");
				for (int row = 0; row < 4; ++row)
				{
					ImGui::Text("%.3f %.3f %.3f %.3f", worldM.m[row][0], worldM.m[row][1], worldM.m[row][2], worldM.m[row][3]);
				}
				ImGui::TreePop();
			}
		}

	};
}

ECS_AUTO_EDITOR_COMPONENT_CATEGORY(Transform, ECS::TransformComponent, ECS_EDITOR_COMPONENT_TYPE_KEY(TransformComponent), ECS::Editor::ComponentCategory::Transform, -100);
ECS_AUTO_SERIALIZE_COMPONENT(TransformSerialize, ECS::TransformComponent, ECS_COMPONENT_TYPE_KEY(TransformComponent), -100);
