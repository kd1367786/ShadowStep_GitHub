#include "Pch.h"
#include "Framework/Audio/MyAudio.h"

#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Asset/AssetMeta.h"

#include <xapofx.h>

namespace
{
	constexpr size_t kDefaultSoundReserveCount = 64;

	std::wstring ToWide(std::string_view text)
	{
		if (text.empty()) return L"";

		auto convert = [&](UINT codePage) -> std::wstring
		{
			const int length = ::MultiByteToWideChar(codePage, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
			if (length <= 0) return L"";

			std::wstring wide(static_cast<size_t>(length), L'\0');
			::MultiByteToWideChar(codePage, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
			return wide;
		};

		// まずUTF-8として扱い、失敗した場合だけOS既定コードページを試す。
		std::wstring wide = convert(CP_UTF8);
		if (!wide.empty()) return wide;
		return convert(CP_ACP);
	}


	constexpr std::uint32_t kSoundSourceCacheVersion = 1u;

	bool TryResolveSoundBinaryCachePath(const std::wstring& sourcePath, std::wstring& outCachePath)
	{
		outCachePath.clear();
		if (sourcePath.empty()) return false;
		const std::filesystem::path src(sourcePath);
		std::string ext = Win32PathUtils::FsPathToUtf8Generic(src.extension());
		if (ext.empty()) ext = ".wav";
		auto lookup = AssetMeta::EnsureSourceCopyCache(src, AssetMeta::AssetType::Sound, "source-copy",
			kSoundSourceCacheVersion, std::filesystem::path("AssetCache") / "SoundCache", ext, "runtime");
		if (!lookup.valid) return false;
		outCachePath = lookup.cachePath.wstring();
		return true;
	}

	std::string NormalizeSoundKey(std::string_view fileName, std::string& outResolved)
	{
		outResolved.assign(fileName.begin(), fileName.end());
		std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(outResolved.c_str());
		if (!resolved.empty()) outResolved = std::move(resolved);

		std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(outResolved);
		std::error_code ec;
		path = std::filesystem::absolute(path, ec);
		if (ec) path = Win32PathUtils::Utf8ToFsPath(outResolved);
		path = path.lexically_normal();
		std::string key = Win32PathUtils::FsPathToUtf8Generic(path);
#if defined(_WIN32)
		for (char& c : key)
		{
			const unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
		}
#endif
		return key;
	}
}

//======================================================
// オーディオ管理
//======================================================
void MyAudio::Init()
{
	DirectX::AUDIO_ENGINE_FLAGS flags = DirectX::AudioEngine_ReverbUseFilters;
#ifdef _DEBUG
	flags |= DirectX::AudioEngine_Debug;
#endif
	m_engine = std::make_unique<DirectX::AudioEngine>(flags);
	m_engine->SetReverb(DirectX::Reverb_Default);

	m_listener.OrientFront = { 0, 0, 1 };

	m_sounds.reserve(kDefaultSoundReserveCount);
	m_active.reserve(kDefaultSoundReserveCount);
	m_sceneTransitionVolume = 1.0f;
}

void MyAudio::Update()
{
	// シーン側の待ちが外されないまま（シーンが途中で切り替わった等）でも、音が出ないままにはしない。
	constexpr unsigned long long kSceneIntroHoldLimitMs = 20000;
	if ((m_outputHolds & static_cast<uint32_t>(OutputHold::SceneIntro)) != 0 &&
		::GetTickCount64() - m_sceneIntroHoldStartMs > kSceneIntroHoldLimitMs)
	{
		SetOutputHold(OutputHold::SceneIntro, false);
	}

	if (m_engine)
	{
		if (!m_engine->Update())
		{
			if (m_engine->IsCriticalError())
			{
				// オーディオデバイス喪失などからの復帰を試みる。
				m_engine->Reset();
				// マスターの声が作り直されるので、こもり用の EQ も差し直す。
				m_masterEqReady = false;
				m_masterEqEnabled = false;
				m_masterEqFailed = false;
				ApplyMasterMuffle();
				// 出力を止めている最中に作り直した場合は、止めた状態に戻す。
				if (m_engineSuspended) m_engine->Suspend();
			}
		}
	}

	m_active.erase(
		std::remove_if(m_active.begin(), m_active.end(),
			[](const std::shared_ptr<SoundInstance>& sound)
			{
				return !sound || sound->IsStopped();
			}),
		m_active.end());
}

void MyAudio::Release()
{
	StopAll();
	m_active.clear();
	m_sounds.clear();
	m_engine.reset();
	m_sceneTransitionVolume = 1.0f;
	m_timePitch = 0.0f;
	m_timeVolume = 1.0f;
	m_timeMuffle = 0.0f;
	m_masterEqReady = false;
	m_masterEqEnabled = false;
	m_masterEqFailed = false;
}

void MyAudio::SetTimeMix(float pitchOctaves, float volume, float muffle)
{
	pitchOctaves = std::isfinite(pitchOctaves) ? (std::clamp)(pitchOctaves, -1.0f, 1.0f) : 0.0f;
	volume = std::isfinite(volume) ? (std::clamp)(volume, 0.0f, 2.0f) : 1.0f;
	muffle = std::isfinite(muffle) ? (std::clamp)(muffle, 0.0f, 1.0f) : 0.0f;

	// 毎フレーム呼ばれるので、変わっていなければ何もしない。
	const bool mixChanged = std::fabs(pitchOctaves - m_timePitch) > 0.0005f || std::fabs(volume - m_timeVolume) > 0.0005f;
	const bool muffleChanged = std::fabs(muffle - m_timeMuffle) > 0.002f || (muffle <= 0.0f && m_masterEqEnabled);
	m_timePitch = pitchOctaves;
	m_timeVolume = volume;
	m_timeMuffle = muffle;

	if (mixChanged)
	{
		for (auto& sound : m_active)
		{
			if (sound) sound->SetTimeMix(m_timePitch, m_timeVolume);
		}
	}
	if (muffleChanged) ApplyMasterMuffle();
}

bool MyAudio::EnsureMasterEq()
{
	if (m_masterEqReady) return true;
	if (m_masterEqFailed || !m_engine) return false;

	IXAudio2MasteringVoice* master = m_engine->GetMasterVoice();
	if (!master)
	{
		m_masterEqFailed = true;
		return false;
	}

	XAUDIO2_VOICE_DETAILS details{};
	master->GetVoiceDetails(&details);

	// XAudio2 標準の 4 バンド EQ（FXEQ）をマスターへ差す。最初は無効にしておき、こもらせる時だけ有効にする。
	IUnknown* eq = nullptr;
	if (FAILED(CreateFX(__uuidof(FXEQ), &eq)) || !eq)
	{
		m_masterEqFailed = true;
		::OutputDebugStringW(L"MyAudio: FXEQ create failed. Time muffle disabled.\n");
		return false;
	}

	XAUDIO2_EFFECT_DESCRIPTOR desc{};
	desc.pEffect = eq;
	desc.InitialState = FALSE;
	desc.OutputChannels = details.InputChannels;
	XAUDIO2_EFFECT_CHAIN chain{};
	chain.EffectCount = 1;
	chain.pEffectDescriptors = &desc;
	const HRESULT hr = master->SetEffectChain(&chain);
	eq->Release();
	if (FAILED(hr))
	{
		m_masterEqFailed = true;
		::OutputDebugStringW(L"MyAudio: SetEffectChain(FXEQ) failed. Time muffle disabled.\n");
		return false;
	}

	m_masterEqReady = true;
	m_masterEqEnabled = false;
	return true;
}

void MyAudio::ApplyMasterMuffle()
{
	if (!m_engine) return;
	IXAudio2MasteringVoice* master = m_engine->GetMasterVoice();
	if (!master) return;

	if (m_timeMuffle <= 0.001f)
	{
		if (m_masterEqReady && m_masterEqEnabled)
		{
			master->DisableEffect(0);
			m_masterEqEnabled = false;
		}
		return;
	}
	if (!EnsureMasterEq()) return;

	// 低い音を少し持ち上げ、高い音ほど削る（水の中や壁の向こうで聞くような音）。
	const float m = m_timeMuffle;
	auto lerp = [m](float a, float b) { return a + (b - a) * m; };
	FXEQ_PARAMETERS params{};
	params.FrequencyCenter0 = 120.0f;  params.Gain0 = lerp(1.0f, 1.35f);          params.Bandwidth0 = 1.0f;
	params.FrequencyCenter1 = 900.0f;  params.Gain1 = lerp(1.0f, 0.85f);          params.Bandwidth1 = 1.0f;
	params.FrequencyCenter2 = 3200.0f; params.Gain2 = lerp(1.0f, 0.30f);          params.Bandwidth2 = 1.2f;
	params.FrequencyCenter3 = 9000.0f; params.Gain3 = lerp(1.0f, FXEQ_MIN_GAIN);  params.Bandwidth3 = 1.6f;
	master->SetEffectParameters(0, &params, sizeof(params));
	if (!m_masterEqEnabled)
	{
		master->EnableEffect(0);
		m_masterEqEnabled = true;
	}
}

void MyAudio::SetListenerMatrix(const Math::Matrix& world)
{
	m_listener.SetPosition(world.Translation());
	m_listener.OrientFront = world.Backward();
}

void MyAudio::LoadSounds(std::initializer_list<std::string_view> fileNames)
{
	m_sounds.reserve(m_sounds.size() + fileNames.size());

	for (std::string_view fileName : fileNames)
	{
		GetOrLoadSound(fileName);
	}
}

std::shared_ptr<Sound> MyAudio::GetOrLoadSound(std::string_view fileName)
{
	if (!m_engine) return nullptr;

	std::string resolved;
	std::string key = NormalizeSoundKey(fileName, resolved);
	auto it = m_sounds.find(key);
	if (it != m_sounds.end()) return it->second;

	auto sound = std::make_shared<Sound>();
	if (!sound->Load(resolved, m_engine))
	{
		std::wstring message = L"MyAudio: Sound load failed: ";
		message += ToWide(fileName);
		message += L"\n";
		::OutputDebugStringW(message.c_str());
		return nullptr;
	}
	if (!m_loudnessLoaded) LoadLoudnessTable();
	sound->SetLoudnessGain(LookupLoudnessGain(key));

	m_sounds.emplace(std::move(key), sound);
	return sound;
}

std::shared_ptr<SoundInstance> MyAudio::Play(std::string_view fileName, bool loop)
{
	auto sound = GetOrLoadSound(fileName);
	if (!sound) return nullptr;

	auto instance = std::make_shared<SoundInstance>(sound);
	if (!instance->Create()) return nullptr;

	instance->SetSceneTransitionVolume(m_sceneTransitionVolume);
	instance->SetVolume(m_masterVolume);
	instance->SetTimeMix(m_timePitch, m_timeVolume);
	instance->Play(loop);

	m_active.push_back(instance);
	return instance;
}

std::shared_ptr<SoundInstance3D> MyAudio::Play3D(std::string_view fileName, const Math::Vector3& pos, bool loop)
{
	auto sound = GetOrLoadSound(fileName);
	if (!sound) return nullptr;

	auto instance = std::make_shared<SoundInstance3D>(sound, m_listener);
	if (!instance->Create()) return nullptr;

	instance->SetSceneTransitionVolume(m_sceneTransitionVolume);
	instance->SetVolume(m_masterVolume);
	instance->SetTimeMix(m_timePitch, m_timeVolume);
	instance->Play(loop);
	instance->SetPos(pos);

	m_active.push_back(instance);
	return instance;
}


void MyAudio::LoadLoudnessTable()
{
	m_loudnessLoaded = true;
	m_loudnessGain.clear();

	// 1行 = 「倍率<TAB>Asset/Sound/... のパス」。# から始まる行は説明。
	std::string tablePath = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow("Data/Audio/SoundLoudness.txt");
	if (tablePath.empty()) tablePath = "Data/Audio/SoundLoudness.txt";
	std::ifstream in(Win32PathUtils::Utf8ToFsPath(tablePath));
	if (!in) return;

	std::string line;
	while (std::getline(in, line))
	{
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF) line.erase(0, 3); // BOM
		if (line.empty() || line[0] == '#') continue;
		const size_t tab = line.find('\t');
		if (tab == std::string::npos) continue;
		float gain = 1.0f;
		try { gain = std::stof(line.substr(0, tab)); }
		catch (...) { continue; }
		if (!std::isfinite(gain)) continue;
		std::string path = line.substr(tab + 1);
		for (char& c : path)
		{
			if (c == '\\') c = '/';
			const unsigned char u = static_cast<unsigned char>(c);
			if (u >= 'A' && u <= 'Z') c = static_cast<char>(u - 'A' + 'a');
		}
		m_loudnessGain[path] = (std::clamp)(gain, 0.0f, 8.0f);
	}
}

float MyAudio::LookupLoudnessGain(const std::string& normalizedKey) const
{
	if (m_loudnessGain.empty()) return 1.0f;
	// キーは小文字の絶対パス。表は「asset/sound/...」から先で引く。
	const size_t at = normalizedKey.rfind("/asset/sound/");
	if (at == std::string::npos) return 1.0f;
	const auto it = m_loudnessGain.find(normalizedKey.substr(at + 1));
	return it != m_loudnessGain.end() ? it->second : 1.0f;
}

void MyAudio::SetSceneTransitionVolume(float volume)
{
	m_sceneTransitionVolume = (std::clamp)(volume, 0.0f, 1.0f);
	for (auto& sound : m_active)
	{
		if (sound) sound->SetSceneTransitionVolume(m_sceneTransitionVolume);
	}
}

void MyAudio::SetOutputHold(OutputHold hold, bool on)
{
	const uint32_t bit = static_cast<uint32_t>(hold);
	const bool wasOn = (m_outputHolds & bit) != 0;
	if (wasOn == on) return;
	if (on)
	{
		m_outputHolds |= bit;
		if (hold == OutputHold::SceneIntro) m_sceneIntroHoldStartMs = ::GetTickCount64();
	}
	else
	{
		m_outputHolds &= ~bit;
	}
	ApplyOutputHolds();
}

void MyAudio::ApplyOutputHolds()
{
	const bool suspend = m_outputHolds != 0;
	if (!m_engine || suspend == m_engineSuspended) return;
	m_engineSuspended = suspend;
	if (suspend) m_engine->Suspend();
	else m_engine->Resume();
}

void MyAudio::StopAll()
{
	for (auto& sound : m_active)
	{
		if (sound) sound->Stop();
	}

	// EditorのPlay停止やScene復元後に、MyAudio側の保持でSoundEffectInstanceだけが
	// 生き残ると音がEditへ繰り越される。停止後は参照も手放して次回Playへ持ち越さない。
	m_active.clear();
}

void MyAudio::PauseAll()
{
	for (auto& sound : m_active)
	{
		if (sound) sound->Pause();
	}
}

void MyAudio::ResumeAll()
{
	for (auto& sound : m_active)
	{
		if (sound) sound->Resume();
	}
}

MyAudio& MyAudio::Instance()
{
	static MyAudio instance;
	return instance;
}

//======================================================
// サウンド
//======================================================
bool Sound::Load(std::string_view fileName, const std::unique_ptr<DirectX::AudioEngine>& engine)
{
	if (!engine || fileName.empty()) return false;

	try
	{
		const std::string requested(fileName);
		std::string resolved = Win32PathUtils::ResolvePortableProjectPathUtf8NoThrow(requested.c_str());
		if (resolved.empty()) resolved = requested;

		const std::wstring widePath = ToWide(resolved);
		if (widePath.empty()) return false;

		// SoundEffect はファイルパス入力なので、project assetはGUID固定名の
		// AssetCache/SoundCacheへatomic copyし、元ファイル未変更なら再コピーしない。
		std::wstring loadPath = widePath;
		std::wstring cachePath;
		if (TryResolveSoundBinaryCachePath(widePath, cachePath))
		{
			loadPath = cachePath;
		}

		m_effect = std::make_unique<DirectX::SoundEffect>(engine.get(), loadPath.c_str());
	}
	catch (...)
	{
		return false;
	}

	return true;
}

std::unique_ptr<DirectX::SoundEffectInstance> Sound::CreateInstance(DirectX::SOUND_EFFECT_INSTANCE_FLAGS flags)
{
	if (!m_effect) return nullptr;
	return m_effect->CreateInstance(flags);
}

//======================================================
// サウンドインスタンス
//======================================================
bool SoundInstance::Create()
{
	if (!m_sound) return false;
	m_inst = m_sound->CreateInstance(DirectX::SoundEffectInstance_Default);
	return m_inst != nullptr;
}

void SoundInstance::Play(bool loop)
{
	if (!m_inst) return;
	m_inst->Stop();
	m_inst->Play(loop);
}

bool SoundInstance::IsStopped() const
{
	return !m_inst || m_inst->GetState() == DirectX::SoundState::STOPPED;
}

bool SoundInstance::IsPlaying() const
{
	return m_inst && m_inst->GetState() == DirectX::SoundState::PLAYING;
}

bool SoundInstance::IsPaused() const
{
	return m_inst && m_inst->GetState() == DirectX::SoundState::PAUSED;
}

//======================================================
// 3Dサウンドインスタンス
//======================================================
bool SoundInstance3D::Create()
{
	if (!m_sound) return false;

	const auto flags = DirectX::SoundEffectInstance_Default
		| DirectX::SoundEffectInstance_Use3D
		| DirectX::SoundEffectInstance_ReverbUseFilters;

	m_inst = m_sound->CreateInstance(flags);
	return m_inst != nullptr;
}

void SoundInstance3D::Play(bool loop)
{
	SoundInstance::Play(loop);
}

void SoundInstance3D::SetPos(const Math::Vector3& pos)
{
	if (!m_inst) return;
	m_emitter.SetPosition(pos);
	m_inst->Apply3D(m_ownerListener, m_emitter, false);
}

void SoundInstance3D::SetCurveDistanceScaler(float scaler)
{
	if (!m_inst) return;
	m_emitter.CurveDistanceScaler = scaler;
	m_inst->Apply3D(m_ownerListener, m_emitter, false);
}
