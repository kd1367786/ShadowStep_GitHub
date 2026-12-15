#pragma once

#include <memory>
#include <DirectXMath.h>
#include <SimpleMath.h>
#include <json.hpp>

#include "Framework/Core/EngineCoreAPI.h"
#include "Framework/Core/Transform.h"
#include "Framework/Shader/ShaderPhase.h"
#include "Framework/ECS/ECSWorld.h"

class StandardShader;

class ENGINECORE_API GameObject : public std::enable_shared_from_this<GameObject>
{
public:
	GameObject() = default;
	virtual ~GameObject() = default;

	// 更新処理。
	virtual void PreUpdate() {}
	virtual void Update() {}
	virtual void PostUpdate() {}

	virtual void PreDraw() {}
	virtual void Draw() {}
	virtual void PostDraw() {}

	virtual void DrawSprite() const {}

	virtual void Init() {}
	virtual void Release() {}

	Transform& GetTransform() { return m_transform; }
	const Transform& GetTransform() const { return m_transform; }

	void SetPosition(const DirectX::XMFLOAT3& pos) { m_transform.position = pos; m_transform.matrixMode = false; m_transform.MarkDirty(); }
	void SetRotation(const DirectX::XMFLOAT3& rot) { m_transform.rotation = rot; m_transform.matrixMode = false; m_transform.MarkDirty(); }
	void SetScale(const DirectX::XMFLOAT3& scl) { m_transform.scale = scl; m_transform.matrixMode = false; m_transform.MarkDirty(); }

	void SetColor(const DirectX::SimpleMath::Vector4& color) { m_color = color; }
	const DirectX::SimpleMath::Vector4& GetColor() const { return m_color; }

	void Destroy() { m_destroyed = true; }
	bool IsDestroyed() const { return m_destroyed; }

	// m_updateMask は保存対象の編集設定。
	// m_runtimeUpdateStopMask / m_globalUpdateRunMask はPlay中だけ使う一時状態で保存しない。
	void SetUpdateMask(ECS::SystemPhaseMask mask) { m_updateMask = mask; }
	ECS::SystemPhaseMask GetUpdateMask() const { return m_updateMask; }
	void StopUpdatePhases(ECS::SystemPhaseMask phases) { m_updateMask &= ~phases; m_globalUpdateRunMask &= ~phases; }
	void ResumeUpdatePhases(ECS::SystemPhaseMask phases) { m_updateMask |= phases; }
	void RuntimeStopUpdatePhases(ECS::SystemPhaseMask phases) { m_runtimeUpdateStopMask |= phases; m_globalUpdateRunMask &= ~phases; }
	void RuntimeResumeUpdatePhases(ECS::SystemPhaseMask phases) { m_runtimeUpdateStopMask &= ~phases; }
	void ClearRuntimeUpdateStopMask(ECS::SystemPhaseMask phases = ECS::SystemPhaseMask_All) { m_runtimeUpdateStopMask &= ~phases; }
	ECS::SystemPhaseMask GetRuntimeUpdateStopMask() const { return m_runtimeUpdateStopMask; }
	void ResetRuntimeUpdateControl() { m_runtimeUpdateStopMask = ECS::SystemPhaseMask_None; m_globalUpdateRunMask = ECS::SystemPhaseMask_None; }
	void AllowUpdateDuringGlobalStop(ECS::SystemPhaseMask phases) { m_globalUpdateRunMask |= phases; }
	void DisallowUpdateDuringGlobalStop(ECS::SystemPhaseMask phases) { m_globalUpdateRunMask &= ~phases; }
	void ClearGlobalUpdateRunMask(ECS::SystemPhaseMask phases = ECS::SystemPhaseMask_All) { m_globalUpdateRunMask &= ~phases; }
	ECS::SystemPhaseMask GetGlobalUpdateRunMask() const { return m_globalUpdateRunMask; }
	bool ShouldRunPhase(ECS::SystemPhase phase) const { return (m_updateMask & ECS::PhaseBit(phase)) != 0; }
	bool ShouldRunPhase(ECS::SystemPhase phase, ECS::SystemPhaseMask globallyStoppedPhases) const
	{
		const ECS::SystemPhaseMask bit = ECS::PhaseBit(phase);
		// 一括停止中は一時的な実行例外を優先する。
		// RunOnlyで個別の保存設定(m_updateMask)を書き換えずに対象だけを動かせるようにする。
		if ((globallyStoppedPhases & bit) != 0)
		{
			return (m_globalUpdateRunMask & bit) != 0;
		}
		return (m_updateMask & bit) != 0 && (m_runtimeUpdateStopMask & bit) == 0;
	}

	DrawPhase3D GetDrawPhase() const { return m_drawPhase; }
	void SetDrawPhase(DrawPhase3D phase) { m_drawPhase = phase; }

	virtual void SaveData(nlohmann::json& json);
	virtual void LoadData(nlohmann::json& json);
	virtual void ExposeToEditor();

	// Game viewport direct-pick hooks. Derived visual objects should use the same
	// model/texture and world matrix they pass to their Draw/DrawSprite method.
	virtual bool EditorRaycast(const DirectX::XMFLOAT3& rayOrigin,
		const DirectX::XMFLOAT3& rayDirection, float& outDistance) const;
	virtual bool EditorHitTest2D(const DirectX::XMFLOAT2& gamePoint) const;

protected:
	Transform      m_transform{};
	DirectX::SimpleMath::Vector4  m_color = { 1, 1, 1, 1 };
	DrawPhase3D  m_drawPhase = DrawPhase3D::None;
	bool           m_destroyed = false;
	ECS::SystemPhaseMask m_updateMask = ECS::SystemPhaseMask_All;
	ECS::SystemPhaseMask m_runtimeUpdateStopMask = ECS::SystemPhaseMask_None;
	ECS::SystemPhaseMask m_globalUpdateRunMask = ECS::SystemPhaseMask_None;
};
