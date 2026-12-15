#include "Pch.h"
#include "Scr/Common/Live2D/Live2DModel.h"

#include <CubismModelSettingJson.hpp>
#include <CubismDefaultParameterId.hpp>
#include <Id/CubismIdManager.hpp>
#include <Motion/CubismMotion.hpp>
#include <Motion/CubismMotionManager.hpp>
#include <Motion/CubismExpressionMotionManager.hpp>
#include <Motion/CubismBreathUpdater.hpp>
#include <Motion/CubismExpressionUpdater.hpp>
#include <Motion/CubismEyeBlinkUpdater.hpp>
#include <Motion/CubismLipSyncUpdater.hpp>
#include <Motion/CubismLookUpdater.hpp>
#include <Motion/CubismPhysicsUpdater.hpp>
#include <Motion/CubismPoseUpdater.hpp>
#include <Effect/CubismBreath.hpp>
#include <Effect/CubismEyeBlink.hpp>
#include <Effect/CubismLook.hpp>

#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Common/Live2D/Live2DRuntime.h"

namespace HRLive2D
{
	namespace
	{
		Csm::CubismIdHandle Id(const char* name) { return Csm::CubismFramework::GetIdManager()->GetId(name); }

		std::string MotionKey(const char* group, int index)
		{
			return std::string(group ? group : "") + "_" + std::to_string(index);
		}
	}

	Model::Model() = default;

	Model::~Model()
	{
		for (auto& [name, motion] : m_motions) Csm::ACubismMotion::Delete(motion);
		for (auto& [name, motion] : m_expressions) Csm::ACubismMotion::Delete(motion);
		m_motions.clear();
		m_expressions.clear();
		delete m_setting;
		m_setting = nullptr;
	}

	bool Model::ReadJsonFile(const std::string& relative, std::vector<uint8_t>& out) const
	{
		return ReadFileBytes(m_dir + relative, out) && !out.empty();
	}

	const std::shared_ptr<Texture>& Model::TextureAt(int index) const
	{
		static const std::shared_ptr<Texture> kNone;
		return (index >= 0 && index < static_cast<int>(m_textures.size())) ? m_textures[static_cast<size_t>(index)] : kNone;
	}

	bool Model::Load(const std::string& model3JsonPathUtf8, std::string& outError)
	{
		if (!EnsureFramework()) { outError = "Cubism Framework is not available"; return false; }

		const size_t slash = model3JsonPathUtf8.find_last_of("/\\");
		m_dir = slash == std::string::npos ? std::string() : model3JsonPathUtf8.substr(0, slash + 1);

		std::vector<uint8_t> bytes;
		if (!ReadFileBytes(model3JsonPathUtf8, bytes) || bytes.empty())
		{
			outError = "model3.json not found: " + model3JsonPathUtf8;
			return false;
		}
		m_setting = new Csm::CubismModelSettingJson(bytes.data(), static_cast<Csm::csmSizeInt>(bytes.size()));

		// ---- モデル本体 ----
		if (std::strcmp(m_setting->GetModelFileName(), "") == 0 || !ReadJsonFile(m_setting->GetModelFileName(), bytes))
		{
			outError = "moc3 not found";
			return false;
		}
		LoadModel(bytes.data(), static_cast<Csm::csmSizeInt>(bytes.size()), true);
		if (!_model) { outError = "moc3 load failed (version or consistency)"; return false; }

		// ---- 表情 ----
		for (int i = 0; i < m_setting->GetExpressionCount(); ++i)
		{
			const std::string name = m_setting->GetExpressionName(i);
			if (!ReadJsonFile(m_setting->GetExpressionFileName(i), bytes)) continue;
			if (Csm::ACubismMotion* motion = LoadExpression(bytes.data(), static_cast<Csm::csmSizeInt>(bytes.size()), name.c_str()))
				m_expressions[name] = motion;
		}
		if (!m_expressions.empty())
			_updateScheduler.AddUpdatableList(CSM_NEW Csm::CubismExpressionUpdater(*_expressionManager));

		// ---- 物理 ----
		if (std::strcmp(m_setting->GetPhysicsFileName(), "") != 0 && ReadJsonFile(m_setting->GetPhysicsFileName(), bytes))
		{
			LoadPhysics(bytes.data(), static_cast<Csm::csmSizeInt>(bytes.size()));
			if (_physics) _updateScheduler.AddUpdatableList(CSM_NEW Csm::CubismPhysicsUpdater(*_physics));
		}

		// ---- パーツの切り替え ----
		if (std::strcmp(m_setting->GetPoseFileName(), "") != 0 && ReadJsonFile(m_setting->GetPoseFileName(), bytes))
		{
			LoadPose(bytes.data(), static_cast<Csm::csmSizeInt>(bytes.size()));
			if (_pose) _updateScheduler.AddUpdatableList(CSM_NEW Csm::CubismPoseUpdater(*_pose));
		}

		// ---- まばたき ----
		if (m_setting->GetEyeBlinkParameterCount() > 0)
		{
			_eyeBlink = Csm::CubismEyeBlink::Create(m_setting);
			_updateScheduler.AddUpdatableList(CSM_NEW Csm::CubismEyeBlinkUpdater(m_motionUpdated, *_eyeBlink));
		}
		for (int i = 0; i < m_setting->GetEyeBlinkParameterCount(); ++i) m_eyeBlinkIds.PushBack(m_setting->GetEyeBlinkParameterId(i));

		// ---- 呼吸（公式サンプルと同じ揺れ） ----
		{
			namespace P = Csm::DefaultParameterId;
			_breath = Csm::CubismBreath::Create();
			Csm::csmVector<Csm::CubismBreath::BreathParameterData> breath;
			breath.PushBack(Csm::CubismBreath::BreathParameterData(Id(P::ParamAngleX), 0.0f, 15.0f, 6.5345f, 0.5f));
			breath.PushBack(Csm::CubismBreath::BreathParameterData(Id(P::ParamAngleY), 0.0f, 8.0f, 3.5345f, 0.5f));
			breath.PushBack(Csm::CubismBreath::BreathParameterData(Id(P::ParamAngleZ), 0.0f, 10.0f, 5.5345f, 0.5f));
			breath.PushBack(Csm::CubismBreath::BreathParameterData(Id(P::ParamBodyAngleX), 0.0f, 4.0f, 15.5345f, 0.5f));
			breath.PushBack(Csm::CubismBreath::BreathParameterData(Id(P::ParamBreath), 0.5f, 0.5f, 3.2345f, 0.5f));
			_breath->SetParameters(breath);
			_updateScheduler.AddUpdatableList(CSM_NEW Csm::CubismBreathUpdater(*_breath));
		}

		// ---- 口パク（値は SetMouth で外から入れる） ----
		for (int i = 0; i < m_setting->GetLipSyncParameterCount(); ++i) m_lipSyncIds.PushBack(m_setting->GetLipSyncParameterId(i));
		_updateScheduler.AddUpdatableList(CSM_NEW Csm::CubismLipSyncUpdater(m_lipSyncIds, m_mouth));

		// ---- 視線（SetLook → ドラッグの目標として渡す） ----
		{
			namespace P = Csm::DefaultParameterId;
			_look = Csm::CubismLook::Create();
			Csm::csmVector<Csm::CubismLook::LookParameterData> look;
			look.PushBack(Csm::CubismLook::LookParameterData(Id(P::ParamAngleX), 30.0f));
			look.PushBack(Csm::CubismLook::LookParameterData(Id(P::ParamAngleY), 0.0f, 30.0f));
			look.PushBack(Csm::CubismLook::LookParameterData(Id(P::ParamAngleZ), 0.0f, 0.0f, -30.0f));
			look.PushBack(Csm::CubismLook::LookParameterData(Id(P::ParamBodyAngleX), 10.0f));
			look.PushBack(Csm::CubismLook::LookParameterData(Id(P::ParamEyeBallX), 1.0f));
			look.PushBack(Csm::CubismLook::LookParameterData(Id(P::ParamEyeBallY), 0.0f, 1.0f));
			_look->SetParameters(look);
			_updateScheduler.AddUpdatableList(CSM_NEW Csm::CubismLookUpdater(*_look, *_dragManager));
		}

		_updateScheduler.SortUpdatableList();
		_model->SaveParameters();

		// ---- モーション（先にすべて読んでおく） ----
		for (int g = 0; g < m_setting->GetMotionGroupCount(); ++g)
		{
			const char* group = m_setting->GetMotionGroupName(g);
			for (int i = 0; i < m_setting->GetMotionCount(group); ++i)
			{
				if (!ReadJsonFile(m_setting->GetMotionFileName(group, i), bytes)) continue;
				const std::string key = MotionKey(group, i);
				auto* motion = static_cast<Csm::CubismMotion*>(LoadMotion(bytes.data(), static_cast<Csm::csmSizeInt>(bytes.size()),
					key.c_str(), nullptr, nullptr, m_setting, group, i));
				if (!motion) continue;
				motion->SetEffectIds(m_eyeBlinkIds, m_lipSyncIds);
				m_motions[key] = motion;
			}
		}
		_motionManager->StopAllMotions();

		// ---- テクスチャ（Live2D は sRGB の値のまま合成する前提なので、色変換せずに読む） ----
		for (int i = 0; i < m_setting->GetTextureCount(); ++i)
		{
			std::shared_ptr<Texture> tex;
			const std::string file = m_setting->GetTextureFileName(i);
			if (!file.empty())
			{
				try { tex = AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(m_dir + file), false); }
				catch (...) { tex.reset(); }
				if (!tex) outError += "texture load failed: " + file + "\n";
			}
			m_textures.push_back(std::move(tex));
		}

		m_loaded = true;
		return true;
	}

	bool Model::StartMotion(const char* group, int index, int priority)
	{
		if (!m_loaded || !group) return false;
		const int count = m_setting->GetMotionCount(group);
		if (count <= 0) return false;
		if (index < 0)
		{
			m_seed ^= m_seed << 13; m_seed ^= m_seed >> 17; m_seed ^= m_seed << 5;
			index = static_cast<int>(m_seed % static_cast<uint32_t>(count));
		}
		if (index >= count) return false;

		if (priority == PriorityForce) _motionManager->SetReservePriority(priority);
		else if (!_motionManager->ReserveMotion(priority)) return false;

		const auto it = m_motions.find(MotionKey(group, index));
		if (it == m_motions.end() || !it->second) return false;
		_motionManager->StartMotionPriority(it->second, false, priority);
		return true;
	}

	bool Model::IsMotionFinished()
	{
		return !m_loaded || _motionManager->IsFinished();
	}

	void Model::SetExpression(const std::string& name)
	{
		if (!m_loaded || name == m_expression) return;
		const auto it = m_expressions.find(name);
		if (it == m_expressions.end() || !it->second) return;
		m_expression = name;
		_expressionManager->StartMotion(it->second, false);
	}

	void Model::Update(float dt)
	{
		if (!m_loaded || !_model) return;
		dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);

		m_motionUpdated = false;
		_model->LoadParameters();
		if (_motionManager->IsFinished()) StartMotion(m_idleGroup.c_str(), -1, PriorityIdle);
		else m_motionUpdated = _motionManager->UpdateMotion(_model, dt);
		_model->SaveParameters();

		_updateScheduler.OnLateUpdate(_model, dt);
		_model->Update();
	}
}
