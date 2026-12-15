#pragma once

#include "Framework/Core/EngineCoreAPI.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Sound;
class SoundInstance;
class SoundInstance3D;

//======================================================
// MyAudio : DirectXTK AudioEngine を扱うシングルトン
//======================================================
class ENGINECORE_API MyAudio
{
public:
	static MyAudio& Instance();

	void Init();
	void Update();
	void Release();

	// 3Dサウンド用リスナーの位置と向きを更新する。
	void SetListenerMatrix(const Math::Matrix& world);

	// 複数のサウンドをまとめて事前読み込みする。
	void LoadSounds(std::initializer_list<std::string_view> fileNames);

	// 2D / 3D サウンドを再生する。
	std::shared_ptr<SoundInstance> Play(std::string_view fileName, bool loop = false);
	std::shared_ptr<SoundInstance3D> Play3D(std::string_view fileName, const Math::Vector3& pos, bool loop = false);

	// 再生中の全サウンドをまとめて制御する。
	void StopAll();
	void PauseAll();
	void ResumeAll();

	// 音の出力そのものを止める理由（AudioEngine の Suspend / Resume）。どれか1つでも立っている間は音が出ない。
	// 止めている間に Play した音は、出力を再開した時に頭から鳴り始める。
	//   Startup    : 起動時のロード中（スプラッシュ表示中）。Application がウィンドウを出すまで。
	//   SceneIntro : シーン側の「準備ができるまで暗いまま待つ」間（タイトルの文字の先読みなど）。
	//                外し忘れても音が出ないままにならないよう、立ててから一定時間で自動的に外れる。
	enum class OutputHold : uint32_t { Startup = 1u << 0, SceneIntro = 1u << 1 };
	void SetOutputHold(OutputHold hold, bool on);
	bool IsOutputSuspended() const { return m_outputHolds != 0; }

	void SetMasterVolume(float volume) { m_masterVolume = volume; }
	float GetMasterVolume() const { return m_masterVolume; }

	// Scene transition mix. 1.0 = normal, 0.0 = silent.
	// Kept separate from user/category volume so Iris Out/In can fade all currently
	// playing scene audio without destroying the user's configured volume.
	void SetSceneTransitionVolume(float volume);
	float GetSceneTransitionVolume() const { return m_sceneTransitionVolume; }

	// 時間の流れに合わせた音の加工（タイムミックス）。再生中・これから鳴らす全ての音（SetTimeMixExempt した音を除く）へ掛ける。
	//   pitchOctaves: 音程（オクターブ。0=そのまま、-1〜+1）
	//   volume      : 音量の倍率（1=そのまま）
	//   muffle      : こもり具合（0=そのまま、1=高い音をほぼ消す）。マスターに EQ を差して全体へ掛ける。
	void SetTimeMix(float pitchOctaves, float volume, float muffle);
	float GetTimeMixPitch() const { return m_timePitch; }
	float GetTimeMixVolume() const { return m_timeVolume; }
	float GetTimeMixMuffle() const { return m_timeMuffle; }

	const std::unique_ptr<DirectX::AudioEngine>& GetEngine() const { return m_engine; }
	const DirectX::AudioListener& GetListener() const { return m_listener; }

private:
	MyAudio() = default;
	~MyAudio() { Release(); }
	MyAudio(const MyAudio&) = delete;
	MyAudio& operator=(const MyAudio&) = delete;

	std::shared_ptr<Sound> GetOrLoadSound(std::string_view fileName);

	// 音ごとの音量補正（Data/Audio/SoundLoudness.txt）。素材ごとに録音の大きさがばらばらなので、
	// どこから鳴らしても同じ倍率が掛かるよう、読み込んだ音そのものへ持たせる。
	// 表は Docs/tools/sound_loudness.py が実際の聞こえる大きさ（ラウドネス）を測って作る。
	void LoadLoudnessTable();
	float LookupLoudnessGain(const std::string& normalizedKey) const;
	std::unordered_map<std::string, float> m_loudnessGain;
	bool m_loudnessLoaded = false;

	// 再生中インスタンスを保持し、Updateで停止済みのものを取り除く。
	std::vector<std::shared_ptr<SoundInstance>> m_active;

	// 読み込み済みサウンドのキャッシュ。
	std::unordered_map<std::string, std::shared_ptr<Sound>> m_sounds;

	std::unique_ptr<DirectX::AudioEngine> m_engine;
	DirectX::AudioListener m_listener;

	float m_masterVolume = 1.0f;
	float m_sceneTransitionVolume = 1.0f;
	uint32_t m_outputHolds = 0;
	bool     m_engineSuspended = false;
	unsigned long long m_sceneIntroHoldStartMs = 0;
	void ApplyOutputHolds();

	// タイムミックス（時間の流れに合わせた音の加工）
	void ApplyMasterMuffle();
	bool EnsureMasterEq();
	float m_timePitch = 0.0f;
	float m_timeVolume = 1.0f;
	float m_timeMuffle = 0.0f;
	bool m_masterEqReady = false;
	bool m_masterEqEnabled = false;
	bool m_masterEqFailed = false;
};

//======================================================
// Sound : サウンドデータ本体
//======================================================
class Sound
{
public:
	bool Load(std::string_view fileName, const std::unique_ptr<DirectX::AudioEngine>& engine);

	std::unique_ptr<DirectX::SoundEffectInstance> CreateInstance(DirectX::SOUND_EFFECT_INSTANCE_FLAGS flags);

	// 音量補正の倍率。再生する全てのインスタンスの音量へ掛かる（1 = そのまま）。
	void SetLoudnessGain(float gain) { m_loudnessGain = (std::max)(0.0f, gain); }
	float GetLoudnessGain() const { return m_loudnessGain; }

private:
	std::unique_ptr<DirectX::SoundEffect> m_effect;
	float m_loudnessGain = 1.0f;
};

//======================================================
// SoundInstance : 2Dサウンド再生インスタンス
//======================================================
class ENGINECORE_API SoundInstance : public std::enable_shared_from_this<SoundInstance>
{
public:
	explicit SoundInstance(std::shared_ptr<Sound> sound)
		: m_sound(std::move(sound)) {}

	virtual bool Create();
	virtual void Play(bool loop = false);

	void Stop() { if (m_inst) m_inst->Stop(); }
	void Pause() { if (m_inst) m_inst->Pause(); }
	void Resume() { if (m_inst) m_inst->Resume(); }

	void SetVolume(float volume)
	{
		m_baseVolume = (std::max)(0.0f, volume);
		ApplyVolume();
	}
	void SetSceneTransitionVolume(float volume)
	{
		m_sceneTransitionVolume = (std::clamp)(volume, 0.0f, 1.0f);
		ApplyVolume();
	}
	// 音そのものの音程（オクターブ）。タイムミックスの音程はこれに足される。
	void SetPitch(float pitch)
	{
		m_basePitch = pitch;
		ApplyPitch();
	}

	// タイムミックス（MyAudio::SetTimeMix）の影響を受けない音にする。メニューや時間制御そのものの効果音に使う。
	void SetTimeMixExempt(bool exempt)
	{
		m_timeMixExempt = exempt;
		ApplyPitch();
		ApplyVolume();
	}
	bool IsTimeMixExempt() const { return m_timeMixExempt; }

	void SetTimeMix(float pitchOctaves, float volume)
	{
		m_timePitch = pitchOctaves;
		m_timeVolume = (std::max)(0.0f, volume);
		ApplyPitch();
		ApplyVolume();
	}

	bool IsStopped() const;
	bool IsPlaying() const;
	bool IsPaused() const;

protected:
	void ApplyVolume()
	{
		const float timeVolume = m_timeMixExempt ? 1.0f : m_timeVolume;
		const float loudnessGain = m_sound ? m_sound->GetLoudnessGain() : 1.0f;
		if (m_inst) m_inst->SetVolume(m_baseVolume * loudnessGain * m_sceneTransitionVolume * timeVolume);
	}

	void ApplyPitch()
	{
		const float pitch = m_basePitch + (m_timeMixExempt ? 0.0f : m_timePitch);
		if (m_inst) m_inst->SetPitch((std::clamp)(pitch, -1.0f, 1.0f));
	}

	std::shared_ptr<Sound> m_sound;
	std::unique_ptr<DirectX::SoundEffectInstance> m_inst;
	float m_baseVolume = 1.0f;
	float m_sceneTransitionVolume = 1.0f;
	float m_basePitch = 0.0f;
	float m_timePitch = 0.0f;
	float m_timeVolume = 1.0f;
	bool m_timeMixExempt = false;
};

//======================================================
// SoundInstance3D : 3Dサウンド再生インスタンス
//======================================================
class ENGINECORE_API SoundInstance3D : public SoundInstance
{
public:
	SoundInstance3D(std::shared_ptr<Sound> sound, const DirectX::AudioListener& ownerListener)
		: SoundInstance(std::move(sound)), m_ownerListener(ownerListener) {}

	bool Create() override;
	void Play(bool loop = false) override;

	void SetPos(const Math::Vector3& pos);
	void SetCurveDistanceScaler(float scaler);

private:
	DirectX::AudioEmitter m_emitter;
	const DirectX::AudioListener& m_ownerListener;
};
