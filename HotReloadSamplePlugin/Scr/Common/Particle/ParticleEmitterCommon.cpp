#include "Pch.h"
#include "Scr/Common/Particle/ParticleEmitterCommon.h"
#include <imgui_stdlib.h>

#include "Framework/Core/ExceptionDiagnostics.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Runtime/GamePauseState.h"
#include "Scr/Common/Physics/sys_PhysicsCollider.h"

using namespace DirectX;

namespace
{
	float Finite(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

	void LoadFloat(const Json& json, const char* key, float& out)
	{
		if (json.contains(key) && json[key].is_number())
		{
			const float v = json[key].get<float>();
			if (std::isfinite(v)) out = v;
		}
	}

	void LoadFloats(const Json& json, const char* key, float* dst, int count)
	{
		if (!json.contains(key) || !json[key].is_array() || static_cast<int>(json[key].size()) < count) return;
		for (int i = 0; i < count; ++i)
		{
			if (json[key][i].is_number())
			{
				const float v = json[key][i].get<float>();
				if (std::isfinite(v)) dst[i] = v;
			}
		}
	}

	Json Vec(const XMFLOAT3& v) { return Json::array({ v.x, v.y, v.z }); }
	Json Vec(const XMFLOAT4& v) { return Json::array({ v.x, v.y, v.z, v.w }); }

	void Tooltip(const char* text)
	{
		if (ImGui::IsItemHovered())
		{
			ImGui::BeginTooltip();
			ImGui::TextUnformatted(text);
			ImGui::EndTooltip();
		}
	}

	ParticleEmitterRuntime::AlphaProvider& AlphaProviderSlot()
	{
		static ParticleEmitterRuntime::AlphaProvider provider = nullptr;
		return provider;
	}

	ParticleEmitterRuntime::AlphaProvider& TimeScaleProviderSlot()
	{
		static ParticleEmitterRuntime::AlphaProvider provider = nullptr;
		return provider;
	}
}

// =====================================================================
// 設定
// =====================================================================
void ParticleEmitterSettings::Sanitize()
{
	space = std::clamp(space, 0, 1);
	shape = std::clamp(shape, 0, 1);
	ratePerSecond = std::clamp(Finite(ratePerSecond, 0.0f), 0.0f, 100000.0f);
	ratePerMeter = std::clamp(Finite(ratePerMeter, 0.0f), 0.0f, 10000.0f);
	minMoveSpeed = std::clamp(Finite(minMoveSpeed, 0.0f), 0.0f, 1000.0f);
	burstOnPlay = std::clamp(burstOnPlay, 0, 100000);
	capacity = std::clamp(capacity, 64, 1 << 20);
	spawnRadius = std::clamp(Finite(spawnRadius, 0.0f), 0.0f, 100.0f);
	lifeMin = std::clamp(Finite(lifeMin, 0.5f), 0.01f, 60.0f);
	lifeMax = std::clamp(Finite(lifeMax, lifeMin), lifeMin, 60.0f);
	speedMin = std::clamp(Finite(speedMin, 0.0f), 0.0f, 1000.0f);
	speedMax = std::clamp(Finite(speedMax, speedMin), speedMin, 1000.0f);
	directionDeg = Finite(directionDeg, 90.0f);
	spreadDeg = std::clamp(Finite(spreadDeg, 0.0f), 0.0f, 360.0f);
	gravity = std::clamp(Finite(gravity, 0.0f), -1000.0f, 1000.0f);
	drag = std::clamp(Finite(drag, 0.0f), 0.0f, 100.0f);
	sizeStart = std::clamp(Finite(sizeStart, 0.2f), 0.0f, 100.0f);
	sizeEnd = std::clamp(Finite(sizeEnd, 0.0f), 0.0f, 100.0f);
	sizeJitter = std::clamp(Finite(sizeJitter, 0.0f), 0.0f, 1.0f);
	spinMin = std::clamp(Finite(spinMin, 0.0f), -100.0f, 100.0f);
	spinMax = std::clamp(Finite(spinMax, spinMin), spinMin, 100.0f);
	fadeIn = std::clamp(Finite(fadeIn, 0.0f), 0.0f, 1.0f);
	colorBoost = std::clamp(Finite(colorBoost, 1.0f), 0.0f, 32.0f);
	stretch = std::clamp(Finite(stretch, 0.0f), 0.0f, 100.0f);
	screenScale = std::clamp(Finite(screenScale, 0.78f), 0.01f, 100.0f);
	spawnHeightMin = std::clamp(Finite(spawnHeightMin, 0.0f), -100.0f, 100.0f);
	spawnHeightMax = std::clamp(Finite(spawnHeightMax, spawnHeightMin), spawnHeightMin, 100.0f);
	upSpeedMin = std::clamp(Finite(upSpeedMin, 0.0f), -1000.0f, 1000.0f);
	upSpeedMax = std::clamp(Finite(upSpeedMax, upSpeedMin), upSpeedMin, 1000.0f);
	inheritVelocity = std::clamp(Finite(inheritVelocity, 0.0f), -10.0f, 10.0f);
	radiusMin = std::clamp(Finite(radiusMin, 0.03f), 0.001f, 10.0f);
	radiusMax = std::clamp(Finite(radiusMax, radiusMin), radiusMin, 10.0f);
	paletteCount = std::clamp(paletteCount, 0, 4);
	whiteMix = std::clamp(Finite(whiteMix, 0.0f), 0.0f, 1.0f);
	breeze = std::clamp(Finite(breeze, 1.0f), 0.0f, 10.0f);
	swayMin = std::clamp(Finite(swayMin, 0.0f), 0.0f, 100.0f);
	swayMax = std::clamp(Finite(swayMax, swayMin), swayMin, 100.0f);
	swayFrequencyMin = std::clamp(Finite(swayFrequencyMin, 0.1f), 0.0f, 20.0f);
	swayFrequencyMax = std::clamp(Finite(swayFrequencyMax, swayFrequencyMin), swayFrequencyMin, 20.0f);
	restitution = std::clamp(Finite(restitution, 0.5f), 0.0f, 1.0f);
	brightness = std::clamp(Finite(brightness, 1.0f), 0.0f, 32.0f);
	glowSizeScale = std::clamp(Finite(glowSizeScale, 1.0f), 0.01f, 100.0f);
}

void ParticleEmitterSettings::SaveData(Json& json) const
{
	json["space"] = space;
	json["playOnStart"] = playOnStart;
	json["loop"] = loop;
	json["previewInEditor"] = previewInEditor;
	json["ratePerSecond"] = ratePerSecond;
	json["ratePerMeter"] = ratePerMeter;
	json["minMoveSpeed"] = minMoveSpeed;
	json["burstOnPlay"] = burstOnPlay;
	json["capacity"] = capacity;
	json["texturePath"] = texturePath;
	json["additive"] = additive;
	json["offset"] = Vec(offset);
	json["spawnRadius"] = spawnRadius;
	json["lifeMin"] = lifeMin;
	json["lifeMax"] = lifeMax;
	json["speedMin"] = speedMin;
	json["speedMax"] = speedMax;
	json["gravity"] = gravity;
	json["drag"] = drag;
	json["colorStart"] = Vec(colorStart);
	json["colorBoost"] = colorBoost;
	json["directionDeg"] = directionDeg;
	json["spreadDeg"] = spreadDeg;
	json["sizeStart"] = sizeStart;
	json["sizeEnd"] = sizeEnd;
	json["sizeJitter"] = sizeJitter;
	json["spinMin"] = spinMin;
	json["spinMax"] = spinMax;
	json["fadeIn"] = fadeIn;
	json["colorEnd"] = Vec(colorEnd);
	json["alignToVelocity"] = alignToVelocity;
	json["stretch"] = stretch;
	json["screenScale"] = screenScale;
	json["shape"] = shape;
	json["spawnHeightMin"] = spawnHeightMin;
	json["spawnHeightMax"] = spawnHeightMax;
	json["upSpeedMin"] = upSpeedMin;
	json["upSpeedMax"] = upSpeedMax;
	json["inheritVelocity"] = inheritVelocity;
	json["radiusMin"] = radiusMin;
	json["radiusMax"] = radiusMax;
	json["paletteCount"] = paletteCount;
	json["palette"] = Json::array({ Vec(palette[0]), Vec(palette[1]), Vec(palette[2]), Vec(palette[3]) });
	json["whiteMix"] = whiteMix;
	json["floating"] = floating;
	json["breeze"] = breeze;
	json["swayMin"] = swayMin;
	json["swayMax"] = swayMax;
	json["swayFrequencyMin"] = swayFrequencyMin;
	json["swayFrequencyMax"] = swayFrequencyMax;
	json["bounce"] = bounce;
	json["restitution"] = restitution;
	json["brightness"] = brightness;
	json["glowSizeScale"] = glowSizeScale;
	json["occlusion"] = occlusion;
}

void ParticleEmitterSettings::LoadData(const Json& json)
{
	space = json.value("space", space);
	playOnStart = json.value("playOnStart", playOnStart);
	loop = json.value("loop", loop);
	previewInEditor = json.value("previewInEditor", previewInEditor);
	LoadFloat(json, "ratePerSecond", ratePerSecond);
	LoadFloat(json, "ratePerMeter", ratePerMeter);
	LoadFloat(json, "minMoveSpeed", minMoveSpeed);
	burstOnPlay = json.value("burstOnPlay", burstOnPlay);
	capacity = json.value("capacity", capacity);
	if (json.contains("texturePath") && json["texturePath"].is_string()) texturePath = json["texturePath"].get<std::string>();
	additive = json.value("additive", additive);
	LoadFloats(json, "offset", &offset.x, 3);
	LoadFloat(json, "spawnRadius", spawnRadius);
	LoadFloat(json, "lifeMin", lifeMin);
	LoadFloat(json, "lifeMax", lifeMax);
	LoadFloat(json, "speedMin", speedMin);
	LoadFloat(json, "speedMax", speedMax);
	LoadFloat(json, "gravity", gravity);
	LoadFloat(json, "drag", drag);
	LoadFloats(json, "colorStart", &colorStart.x, 4);
	LoadFloat(json, "colorBoost", colorBoost);
	LoadFloat(json, "directionDeg", directionDeg);
	LoadFloat(json, "spreadDeg", spreadDeg);
	LoadFloat(json, "sizeStart", sizeStart);
	LoadFloat(json, "sizeEnd", sizeEnd);
	LoadFloat(json, "sizeJitter", sizeJitter);
	LoadFloat(json, "spinMin", spinMin);
	LoadFloat(json, "spinMax", spinMax);
	LoadFloat(json, "fadeIn", fadeIn);
	LoadFloats(json, "colorEnd", &colorEnd.x, 4);
	alignToVelocity = json.value("alignToVelocity", alignToVelocity);
	LoadFloat(json, "stretch", stretch);
	LoadFloat(json, "screenScale", screenScale);
	shape = json.value("shape", shape);
	LoadFloat(json, "spawnHeightMin", spawnHeightMin);
	LoadFloat(json, "spawnHeightMax", spawnHeightMax);
	LoadFloat(json, "upSpeedMin", upSpeedMin);
	LoadFloat(json, "upSpeedMax", upSpeedMax);
	LoadFloat(json, "inheritVelocity", inheritVelocity);
	LoadFloat(json, "radiusMin", radiusMin);
	LoadFloat(json, "radiusMax", radiusMax);
	paletteCount = json.value("paletteCount", paletteCount);
	if (json.contains("palette") && json["palette"].is_array())
	{
		const Json& arr = json["palette"];
		for (int i = 0; i < 4 && i < static_cast<int>(arr.size()); ++i)
		{
			Json holder;
			holder["c"] = arr[i];
			LoadFloats(holder, "c", &palette[i].x, 4);
		}
	}
	LoadFloat(json, "whiteMix", whiteMix);
	floating = json.value("floating", floating);
	LoadFloat(json, "breeze", breeze);
	LoadFloat(json, "swayMin", swayMin);
	LoadFloat(json, "swayMax", swayMax);
	LoadFloat(json, "swayFrequencyMin", swayFrequencyMin);
	LoadFloat(json, "swayFrequencyMax", swayFrequencyMax);
	bounce = json.value("bounce", bounce);
	LoadFloat(json, "restitution", restitution);
	LoadFloat(json, "brightness", brightness);
	LoadFloat(json, "glowSizeScale", glowSizeScale);
	occlusion = json.value("occlusion", occlusion);
	Sanitize();
}

void ParticleEmitterSettings::DrawEditor(bool gpu)
{
	const char* spaces[] = { "画面（2Dの粒）", "ワールド（3Dの光の粒）" };
	ImGui::Combo("空間###Space", &space, spaces, IM_ARRAYSIZE(spaces));
	Tooltip("画面: Entity の位置に貼り付き、画面の上を2Dで動く粒。\nワールド: ワールドの中を飛ぶ光の粒（軌跡・輪・霊気）。");
	const bool world3D = (space == World3D);

	ImGui::SeparatorText("出し方");
	ImGui::Checkbox("Play開始で出す###PlayOnStart", &playOnStart);
	Tooltip("OFF の時は NodeGraph の Particle.PlayCue / BurstCue で出します。");
	ImGui::SameLine();
	ImGui::Checkbox("出し続ける###Loop", &loop);
	ImGui::SameLine();
	ImGui::Checkbox("Edit中もプレビュー###PreviewInEditor", &previewInEditor);
	ImGui::DragFloat("出す数 (/秒)###Rate", &ratePerSecond, 0.5f, 0.0f, 100000.0f, "%.1f");
	ImGui::DragFloat("動いた距離で出す数 (/m)###RatePerMeter", &ratePerMeter, 0.1f, 0.0f, 10000.0f, "%.1f");
	Tooltip("Entity が動いた距離に合わせて出します。速さで密度が変わらない（走った跡）。");
	if (ratePerMeter > 0.0f) ImGui::DragFloat("距離で出す最低の速さ (m/秒)###MinMoveSpeed", &minMoveSpeed, 0.01f, 0.0f, 1000.0f);
	ImGui::DragInt("まとめて出す数###Burst", &burstOnPlay, 1.0f, 0, 100000);
	Tooltip("出し始めた瞬間と、Burst ノードで数を指定しない時に出す数。");
	ImGui::DragInt("同時に出せる上限###Capacity", &capacity, 16.0f, 64, 1 << 20);
	Tooltip(gpu ? "GPUのプールの大きさ。超えると古い粒から上書きされます。" : "超えると古い粒から消えます。");
	ImGui::DragFloat3("位置のずれ (ワールド)###Offset", &offset.x, 0.01f);
	ImGui::DragFloat(world3D ? "出る場所のばらつき (m)###SpawnRadius" : "出る場所のばらつき###SpawnRadius", &spawnRadius, 0.01f, 0.0f, 100.0f);
	if (world3D)
	{
		const char* shapes[] = { "ばらばら", "輪（まとめて出す時に等間隔）" };
		ImGui::Combo("形###Shape", &shape, shapes, IM_ARRAYSIZE(shapes));
		ImGui::DragFloatRange2("出る高さ (m)###SpawnHeight", &spawnHeightMin, &spawnHeightMax, 0.01f, -100.0f, 100.0f);
	}

	ImGui::SeparatorText("動き");
	ImGui::DragFloatRange2("寿命 (秒)###Life", &lifeMin, &lifeMax, 0.01f, 0.01f, 60.0f);
	ImGui::DragFloatRange2(world3D ? "横の速さ (m/秒)###Speed" : "速さ###Speed", &speedMin, &speedMax, 0.01f, 0.0f, 1000.0f);
	if (world3D)
	{
		ImGui::DragFloatRange2("上の速さ (m/秒)###UpSpeed", &upSpeedMin, &upSpeedMax, 0.01f, -1000.0f, 1000.0f);
		ImGui::DragFloat("Entity の速さを引き継ぐ###Inherit", &inheritVelocity, 0.01f, -10.0f, 10.0f);
		Tooltip("負の値なら、動いた向きの後ろへ置いていかれます。");
	}
	else
	{
		ImGui::DragFloat("向き (度、90=上)###Direction", &directionDeg, 1.0f, -360.0f, 360.0f);
		ImGui::DragFloat("広がり (度)###Spread", &spreadDeg, 1.0f, 0.0f, 360.0f);
		ImGui::DragFloatRange2("回転の速さ###Spin", &spinMin, &spinMax, 0.05f, -100.0f, 100.0f);
	}
	ImGui::DragFloat("重力 (負で浮く)###Gravity", &gravity, 0.01f, -1000.0f, 1000.0f);
	ImGui::DragFloat("減速###Drag", &drag, 0.01f, 0.0f, 100.0f);
	if (world3D)
	{
		ImGui::Checkbox("空中に漂う###Floating", &floating);
		if (floating)
		{
			ImGui::SameLine();
			ImGui::SetNextItemWidth(120.0f);
			ImGui::DragFloat("そよ風###Breeze", &breeze, 0.01f, 0.0f, 10.0f);
		}
		ImGui::DragFloatRange2("揺れ###Sway", &swayMin, &swayMax, 0.01f, 0.0f, 100.0f);
		ImGui::DragFloatRange2("揺れの速さ (Hz)###SwayFreq", &swayFrequencyMin, &swayFrequencyMax, 0.01f, 0.0f, 20.0f);
		if (gpu)
		{
			ImGui::BeginDisabled();
			bool off = false;
			ImGui::Checkbox("壁や床で跳ね返る（CPUだけ）###Bounce", &off);
			ImGui::EndDisabled();
			Tooltip("GPUでは物理エンジンに問い合わせられないため跳ね返りません。跳ね返したい時は cmp_CpuParticleEmitter を使ってください。");
		}
		else
		{
			ImGui::Checkbox("壁や床で跳ね返る###Bounce", &bounce);
			if (bounce)
			{
				ImGui::SameLine();
				ImGui::SetNextItemWidth(120.0f);
				ImGui::DragFloat("反発###Restitution", &restitution, 0.01f, 0.0f, 1.0f);
			}
		}
	}
	else
	{
		ImGui::Checkbox("動く向きへ伸ばす###AlignToVelocity", &alignToVelocity);
		if (alignToVelocity)
		{
			ImGui::SameLine();
			ImGui::SetNextItemWidth(120.0f);
			ImGui::DragFloat("伸び###Stretch", &stretch, 0.01f, 0.0f, 100.0f);
		}
	}

	ImGui::SeparatorText("見た目");
	ImGui::InputText("画像###Texture", &texturePath);
	if (world3D)
	{
		ImGui::DragFloatRange2("光の芯の半径 (m)###Radius", &radiusMin, &radiusMax, 0.001f, 0.001f, 10.0f, "%.3f");
		ImGui::SliderInt("色の数 (0=単色)###PaletteCount", &paletteCount, 0, 4);
		if (paletteCount == 0) ImGui::ColorEdit4("色###ColorStart", &colorStart.x);
		for (int i = 0; i < paletteCount; ++i)
		{
			ImGui::PushID(i);
			ImGui::ColorEdit3("色###Palette", &palette[i].x);
			ImGui::PopID();
		}
		ImGui::DragFloat("白へ寄せるばらつき###WhiteMix", &whiteMix, 0.01f, 0.0f, 1.0f);
		ImGui::DragFloat("明るさ###Brightness", &brightness, 0.01f, 0.0f, 32.0f);
		ImGui::DragFloat("大きさの倍率###GlowSize", &glowSizeScale, 0.01f, 0.01f, 100.0f);
		ImGui::Checkbox("壁や床の裏を隠す（深度）###Occlusion", &occlusion);
	}
	else
	{
		ImGui::Checkbox("加算（光）###Additive", &additive);
		ImGui::DragFloat("大きさ (始め)###SizeStart", &sizeStart, 0.005f, 0.0f, 100.0f);
		ImGui::DragFloat("大きさ (終わり)###SizeEnd", &sizeEnd, 0.005f, 0.0f, 100.0f);
		ImGui::DragFloat("大きさのばらつき###SizeJitter", &sizeJitter, 0.01f, 0.0f, 1.0f);
		ImGui::DragFloat("2Dの単位の大きさ###ScreenScale", &screenScale, 0.01f, 0.01f, 100.0f);
		ImGui::ColorEdit4("色 (始め)###ColorStart", &colorStart.x);
		ImGui::ColorEdit4("色 (終わり)###ColorEnd", &colorEnd.x);
		ImGui::DragFloat("フェードイン (割合)###FadeIn", &fadeIn, 0.01f, 0.0f, 1.0f);
	}
	ImGui::DragFloat("明るさ (HDR)###ColorBoost", &colorBoost, 0.01f, 0.0f, 32.0f);
	Sanitize();
}

// =====================================================================
// コンポーネント本体
// =====================================================================
ParticleCue* ParticleEmitterComponentBase::FindCue(std::string_view name)
{
	for (ParticleCue& cue : cues)
		if (cue.name == name) return &cue;
	return nullptr;
}

const ParticleCue* ParticleEmitterComponentBase::FindCue(std::string_view name) const
{
	for (const ParticleCue& cue : cues)
		if (cue.name == name) return &cue;
	return nullptr;
}

std::string ParticleEmitterComponentBase::MakeUniqueCueName(std::string_view baseName) const
{
	const std::string base = baseName.empty() ? std::string("NewCue") : std::string(baseName);
	if (!FindCue(base)) return base;
	for (int i = 2; i < 1000; ++i)
	{
		const std::string name = base + "_" + std::to_string(i);
		if (!FindCue(name)) return name;
	}
	return base + "_Copy";
}

ParticleCue& ParticleEmitterComponentBase::AddCue(std::string_view base)
{
	ParticleCue cue;
	cue.name = MakeUniqueCueName(base);
	cues.push_back(std::move(cue));
	return cues.back();
}

bool ParticleEmitterComponentBase::PlayCue(std::string_view name)
{
	ParticleCue* cue = FindCue(name);
	if (!cue) return false;
	cue->requestPlay = true;
	cue->requestStop = false;
	return true;
}

bool ParticleEmitterComponentBase::StopCue(std::string_view name)
{
	ParticleCue* cue = FindCue(name);
	if (!cue) return false;
	cue->requestStop = true;
	cue->requestPlay = false;
	return true;
}

bool ParticleEmitterComponentBase::BurstCue(std::string_view name, int count)
{
	ParticleCue* cue = FindCue(name);
	if (!cue) return false;
	cue->requestBurst += count > 0 ? count : cue->settings.burstOnPlay;
	return true;
}

void ParticleEmitterComponentBase::StopAllCues()
{
	for (ParticleCue& cue : cues)
	{
		cue.requestStop = true;
		cue.requestPlay = false;
	}
}

void ParticleEmitterComponentBase::ClearAllParticles()
{
	for (ParticleCue& cue : cues) cue.requestClear = true;
}

void ParticleEmitterComponentBase::SaveData(Json& json) const
{
	json["version"] = 2;
	json["enabled"] = enabled;
	Json arr = Json::array();
	for (const ParticleCue& cue : cues)
	{
		Json c;
		c["name"] = cue.name;
		cue.settings.SaveData(c);
		arr.push_back(std::move(c));
	}
	json["cues"] = std::move(arr);
}

void ParticleEmitterComponentBase::LoadData(const Json& json)
{
	enabled = json.value("enabled", enabled);
	cues.clear();
	if (json.contains("cues") && json["cues"].is_array())
	{
		for (const Json& c : json["cues"])
		{
			if (!c.is_object()) continue;
			ParticleCue cue;
			if (c.contains("name") && c["name"].is_string()) cue.name = c["name"].get<std::string>();
			cue.settings.LoadData(c);
			if (cue.name.empty() || FindCue(cue.name)) cue.name = MakeUniqueCueName(cue.name);
			cues.push_back(std::move(cue));
		}
	}
	else if (json.contains("ratePerSecond"))
	{
		// 以前の形式（Cue なしで設定が1つだけ）。"Default" の Cue として読む。
		ParticleCue cue;
		cue.name = "Default";
		cue.settings.LoadData(json);
		cue.settings.playOnStart = json.value("playOnStart", true);
		cues.push_back(std::move(cue));
	}
}

void ParticleEmitterComponentBase::DrawCueListEditor(bool gpu)
{
	if (gpu)
	{
		ImGui::TextWrapped("GPUパーティクル: 粒の状態をGPUに置き、Compute Shaderで動かします。数千〜数万個の常時演出向き（壁や床で跳ね返りません）。");
		if (!ShaderManager::Instance().ScreenParticles().IsReady())
			ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "この環境ではGPUの経路を初期化できなかったため描かれません。");
	}
	else
	{
		ImGui::TextWrapped("CPUパーティクル: CPUで動かし、まとめて1回のドローコールで描きます。壁や床で跳ね返せます。数百個までの演出向き。");
	}
	ImGui::TextDisabled("いつ出すかは NodeGraph の「Particle」ノード（PlayCue / StopCue / BurstCue）で決めます。");
	ImGui::Checkbox("有効###Enabled", &enabled);

	int removeIndex = -1;
	for (int i = 0; i < static_cast<int>(cues.size()); ++i)
	{
		ParticleCue& cue = cues[static_cast<size_t>(i)];
		ImGui::PushID(i);
		const std::string header = cue.name + (cue.settings.space == ParticleEmitterSettings::World3D ? "  [ワールド]" : "  [画面]") +
			"  粒:" + std::to_string(cue.debugParticleCount) + (cue.playing ? "  (再生中)" : "") + "###Cue";
		if (ImGui::CollapsingHeader(header.c_str()))
		{
			std::string name = cue.name;
			if (ImGui::InputText("Cue名###Name", &name) && !name.empty() && !FindCue(name)) cue.name = name;
			if (ImGui::SmallButton("再生###Play")) cue.requestPlay = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("停止###Stop")) cue.requestStop = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("まとめて出す###Burst")) cue.requestBurst += (std::max)(cue.settings.burstOnPlay, 20);
			ImGui::SameLine();
			if (ImGui::SmallButton("消す###Clear")) cue.requestClear = true;
			ImGui::SameLine();
			if (ImGui::SmallButton("このCueを削除###Remove")) removeIndex = i;
			cue.settings.DrawEditor(gpu);
		}
		ImGui::PopID();
	}
	if (removeIndex >= 0) cues.erase(cues.begin() + removeIndex);
	if (ImGui::Button("+ Cueを追加###AddCue")) AddCue("NewCue");
}

// =====================================================================
// 実行時の部品
// =====================================================================
bool ParticleEmitterRuntime::ShouldRunGame()
{
	try { return EditorRuntimeState::ShouldRunGameSimulation(); }
	catch (...) { return false; }
}

bool ParticleEmitterRuntime::IsPaused()
{
	try { return GamePauseState::IsEditorPlayPaused() || GamePauseState::IsStopPaused(); }
	catch (...) { return false; }
}

float ParticleEmitterRuntime::RealDeltaSeconds()
{
	float dt = 1.0f / 60.0f;
	try { dt = static_cast<float>(FpsCounter::Instance().GetDeltaSeconds()); }
	catch (...) {}
	if (!std::isfinite(dt) || dt < 0.0f) dt = 0.0f;
	return (std::min)(dt, 0.1f);
}

XMFLOAT3 ParticleEmitterRuntime::WorldPositionOf(ECS::World& world, ECS::Entity e)
{
	if (const auto* tr = world.Get<ECS::TransformComponent>(e))
	{
		const Math::Vector3 p = tr->world.Translation();
		if (std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) return XMFLOAT3(p.x, p.y, p.z);
		return XMFLOAT3(tr->transform.position.x, tr->transform.position.y, tr->transform.position.z);
	}
	return XMFLOAT3(0.0f, 0.0f, 0.0f);
}

std::shared_ptr<Texture> ParticleEmitterRuntime::LoadTexture(const std::string& path)
{
	try
	{
		return AssetsDX12::Instance().LoadTexture(Win32PathUtils::Utf8ToFsPath(path));
	}
	catch (...)
	{
		Debug::LogCaughtExceptionNoThrow("ParticleEmitter", "粒の画像の読み込み");
		return nullptr;
	}
}

void ParticleEmitterRuntime::DeferRelease(std::shared_ptr<void> resource)
{
	if (!resource) return;
	try
	{
		auto& device = Dx12Device::Instance();
		if (device.GetDevice()) device.DeferSharedRelease(std::move(resource), Dx12Device::GetFrameCount());
	}
	catch (...)
	{
		// 意図的に回復: GPU資源解放中の例外は終了処理へ伝播させない。
	}
}

void ParticleEmitterRuntime::SetPresentationAlphaProvider(AlphaProvider provider)
{
	AlphaProviderSlot() = provider;
}

float ParticleEmitterRuntime::PresentationAlpha(const ECS::World* world)
{
	const AlphaProvider provider = AlphaProviderSlot();
	if (!provider) return 1.0f;
	try
	{
		const float a = provider(world);
		return std::isfinite(a) ? std::clamp(a, 0.0f, 1.0f) : 1.0f;
	}
	catch (...)
	{
		return 1.0f;
	}
}

void ParticleEmitterRuntime::SetPresentationTimeScaleProvider(AlphaProvider provider)
{
	TimeScaleProviderSlot() = provider;
}

float ParticleEmitterRuntime::GameplayDeltaSeconds(const ECS::World* world)
{
	bool editorPaused = false;
	try { editorPaused = GamePauseState::IsEditorPlayPaused(); }
	catch (...) {}
	if (editorPaused) return 0.0f;

	const AlphaProvider provider = TimeScaleProviderSlot();
	if (!provider) return IsPaused() ? 0.0f : RealDeltaSeconds();
	float scale = 1.0f;
	try
	{
		scale = provider(world);
		scale = std::isfinite(scale) ? std::clamp(scale, 0.0f, 1.0f) : 1.0f;
	}
	catch (...)
	{
		scale = IsPaused() ? 0.0f : 1.0f;
	}
	return RealDeltaSeconds() * scale;
}

WorldParticleRaycast ParticleEmitterRuntime::MakeRaycast(ECS::World& world, ECS::Entity self, int* budget)
{
	void* selfUser = nullptr;
	if (auto* physics = world.GetSystem<ECS::sys_PhysicsCollider>())
	{
		selfUser = physics->GetColliderUserPointer(self);
	}
	return [selfUser, budget](const XMFLOAT3& from, const XMFLOAT3& to, XMFLOAT3& hitPoint, XMFLOAT3& hitNormal) -> bool
	{
		if (budget)
		{
			if (*budget <= 0) return false;
			--*budget;
		}
		try
		{
			// 演出用のレイ。数が多いので Debug Draw には線を残さない。自分自身には当たらない。
			Physics::ScopedDebugRaySuppression suppress;
			Physics::RaycastHit hit{};
			const Physics::CollisionGroup mask = Physics::CollisionGroup::Default | Physics::CollisionGroup::Static;
			const bool blocked = Physics::PhysicsWorld::Instance().RaycastIgnoringUserByGroupOnly(
				from, to, hit, selfUser, mask, static_cast<uint32_t>(Physics::CollisionType::All));
			if (!blocked || !hit.hit) return false;
			hitPoint = hit.point;
			hitNormal = hit.normal;
			return true;
		}
		catch (...)
		{
			return false;
		}
	};
}

float ParticleEmitterRuntime::Rand(std::mt19937& rng, float lo, float hi)
{
	if (!(hi > lo)) return lo;
	std::uniform_real_distribution<float> d(lo, hi);
	return d(rng);
}

ScreenParticle ParticleEmitterRuntime::MakeScreenParticle(const ParticleEmitterSettings& s, const XMFLOAT3& anchor, std::mt19937& rng)
{
	ScreenParticle p{};
	p.anchor = anchor;
	const float angle = XMConvertToRadians(s.directionDeg + Rand(rng, -0.5f, 0.5f) * s.spreadDeg);
	// 出る場所は円の中に均一に散らす。
	const float r = s.spawnRadius * std::sqrt(Rand(rng, 0.0f, 1.0f));
	const float a = Rand(rng, 0.0f, XM_2PI);
	p.offset = XMFLOAT2(std::cos(a) * r, std::sin(a) * r);
	const float speed = Rand(rng, s.speedMin, s.speedMax);
	p.velocity = XMFLOAT2(std::cos(angle) * speed, std::sin(angle) * speed);
	p.gravity = s.gravity;
	p.drag = s.drag;
	p.life = Rand(rng, s.lifeMin, s.lifeMax);
	p.size0 = s.sizeStart * (1.0f + Rand(rng, -s.sizeJitter, s.sizeJitter));
	p.size1 = s.sizeEnd;
	p.rotation = Rand(rng, 0.0f, XM_2PI);
	p.spin = Rand(rng, s.spinMin, s.spinMax);
	p.color0 = XMFLOAT4(s.colorStart.x * s.colorBoost, s.colorStart.y * s.colorBoost, s.colorStart.z * s.colorBoost, s.colorStart.w);
	p.color1 = XMFLOAT4(s.colorEnd.x * s.colorBoost, s.colorEnd.y * s.colorBoost, s.colorEnd.z * s.colorBoost, s.colorEnd.w);
	p.fadeIn = s.fadeIn;
	p.alignToVelocity = s.alignToVelocity;
	p.stretch = s.stretch;
	p.texture = 0;
	return p;
}

ScreenParticleStyle ParticleEmitterRuntime::MakeStyle(const ParticleEmitterSettings& s, const ScreenParticleView& view)
{
	ScreenParticleStyle style{};
	constexpr float kPixelsPerUnit = 100.0f;
	style.unitPixels = kPixelsPerUnit * view.uiScale * s.screenScale;
	style.depthScaleMin = 0.30f;
	style.depthScaleMax = 1.15f;
	// 2Dの粒は HUD の上に重なるので、画面の高さを超えるほど大きくしない。
	style.softLimitPixels = view.canvasHeight * 0.5f;
	style.hardLimitPixels = view.canvasHeight * 0.95f;
	return style;
}

WorldParticle ParticleEmitterRuntime::MakeWorldParticle(const ParticleEmitterSettings& s, const XMFLOAT3& anchor,
	const XMFLOAT3& entityVelocity, std::mt19937& rng, int ringIndex, int ringCount, float ringStart)
{
	WorldParticle p{};
	const bool ring = (s.shape == ParticleEmitterSettings::Ring) && ringCount > 0;
	const float angle = ring
		? ringStart + XM_2PI * (static_cast<float>(ringIndex) + Rand(rng, -0.2f, 0.2f)) / static_cast<float>(ringCount)
		: Rand(rng, 0.0f, XM_2PI);
	const XMFLOAT3 dir(std::cos(angle), 0.0f, std::sin(angle));
	const float r = ring ? s.spawnRadius : s.spawnRadius * std::sqrt(Rand(rng, 0.0f, 1.0f));
	// ばらばらに出す時は、出る場所と飛ぶ向きを別々に決める（同じ向きにすると外へ広がるだけになる）。
	const float posAngle = ring ? angle : Rand(rng, 0.0f, XM_2PI);
	p.position = XMFLOAT3(
		anchor.x + std::cos(posAngle) * r,
		anchor.y + Rand(rng, s.spawnHeightMin, s.spawnHeightMax),
		anchor.z + std::sin(posAngle) * r);
	const float speed = Rand(rng, s.speedMin, s.speedMax);
	p.velocity = XMFLOAT3(
		dir.x * speed + entityVelocity.x * s.inheritVelocity,
		Rand(rng, s.upSpeedMin, s.upSpeedMax),
		dir.z * speed + entityVelocity.z * s.inheritVelocity);
	p.gravity = s.gravity;
	p.drag = s.drag;
	p.life = Rand(rng, s.lifeMin, s.lifeMax);
	p.radius = Rand(rng, s.radiusMin, s.radiusMax);
	p.restitution = s.restitution;
	p.bounce = s.bounce;
	p.floating = s.floating;
	p.sway = Rand(rng, s.swayMin, s.swayMax);
	p.swayFrequency = Rand(rng, s.swayFrequencyMin, s.swayFrequencyMax);
	p.swayPhase = Rand(rng, 0.0f, XM_2PI);

	XMFLOAT3 color(s.colorStart.x, s.colorStart.y, s.colorStart.z);
	if (s.paletteCount > 0)
	{
		const int i = (std::min)(static_cast<int>(Rand(rng, 0.0f, static_cast<float>(s.paletteCount))), s.paletteCount - 1);
		color = XMFLOAT3(s.palette[i].x, s.palette[i].y, s.palette[i].z);
	}
	const float w = Rand(rng, 0.0f, s.whiteMix);
	p.color = XMFLOAT3(
		(color.x + (1.0f - color.x) * w) * s.colorBoost,
		(color.y + (1.0f - color.y) * w) * s.colorBoost,
		(color.z + (1.0f - color.z) * w) * s.colorBoost);
	return p;
}
