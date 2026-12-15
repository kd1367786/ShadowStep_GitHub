#include "Pch.h"
#include "Scr/Common/Puppet2D/Puppet2D.h"

#include <json.hpp>
#include <fstream>

#include "Framework/Platform/Win32PathUtils.h"

namespace Puppet2D
{
	namespace
	{
		using Json = nlohmann::json;

		float ReadFloat(const Json& j, const char* key, float fallback)
		{
			const auto it = j.find(key);
			return (it != j.end() && it->is_number()) ? it->get<float>() : fallback;
		}

		KeyFrame ReadFrame(const Json& j)
		{
			KeyFrame f{};
			if (!j.is_object()) return f;
			f.x = ReadFloat(j, "x", 0.0f);
			f.y = ReadFloat(j, "y", 0.0f);
			f.rot = ReadFloat(j, "rot", 0.0f);
			f.sx = ReadFloat(j, "sx", 1.0f);
			f.sy = ReadFloat(j, "sy", 1.0f);
			f.opacity = ReadFloat(j, "opacity", 1.0f);
			f.skewX = ReadFloat(j, "skewX", 0.0f);
			f.bendX = ReadFloat(j, "bendX", 0.0f);
			f.bendY = ReadFloat(j, "bendY", 0.0f);
			return f;
		}

		KeyFrame Lerp(const KeyFrame& a, const KeyFrame& b, float t)
		{
			const auto l = [t](float x, float y) { return x + (y - x) * t; };
			KeyFrame f{};
			f.x = l(a.x, b.x); f.y = l(a.y, b.y); f.rot = l(a.rot, b.rot);
			f.sx = l(a.sx, b.sx); f.sy = l(a.sy, b.sy); f.opacity = l(a.opacity, b.opacity);
			f.skewX = l(a.skewX, b.skewX); f.bendX = l(a.bendX, b.bendX); f.bendY = l(a.bendY, b.bendY);
			return f;
		}

		KeyFrame SampleKey(const ParamKey& key, float value)
		{
			const size_t n = (std::min)(key.values.size(), key.frames.size());
			if (n == 0) return KeyFrame{};
			if (n == 1 || value <= key.values[0]) return key.frames[0];
			if (value >= key.values[n - 1]) return key.frames[n - 1];
			for (size_t i = 1; i < n; ++i)
			{
				if (value > key.values[i]) continue;
				const float span = key.values[i] - key.values[i - 1];
				const float t = span > 1.0e-6f ? (value - key.values[i - 1]) / span : 1.0f;
				return Lerp(key.frames[i - 1], key.frames[i], t);
			}
			return key.frames[n - 1];
		}

		// x' = a*x + c*y + tx, y' = b*x + d*y + ty
		struct Affine
		{
			float a = 1.0f, b = 0.0f, c = 0.0f, d = 1.0f, tx = 0.0f, ty = 0.0f;

			static Affine Translate(float x, float y) { Affine m; m.tx = x; m.ty = y; return m; }
			static Affine Rotate(float deg)
			{
				const float r = deg * 0.01745329252f;
				Affine m;
				m.a = std::cos(r); m.b = std::sin(r);
				m.c = -m.b; m.d = m.a;
				return m;
			}
			static Affine Scale(float sx, float sy) { Affine m; m.a = sx; m.d = sy; return m; }

			// this * o（o を先に当てる）
			Affine operator*(const Affine& o) const
			{
				Affine m;
				m.a = a * o.a + c * o.b;
				m.b = b * o.a + d * o.b;
				m.c = a * o.c + c * o.d;
				m.d = b * o.c + d * o.d;
				m.tx = a * o.tx + c * o.ty + tx;
				m.ty = b * o.tx + d * o.ty + ty;
				return m;
			}
			void Apply(float x, float y, float& ox, float& oy) const
			{
				ox = a * x + c * y + tx;
				oy = b * x + d * y + ty;
			}
		};

		uint32_t NextRandom(uint32_t& s)
		{
			s ^= s << 13; s ^= s >> 17; s ^= s << 5;
			return s;
		}
		float Random01(uint32_t& s) { return static_cast<float>(NextRandom(s) & 0xFFFFFFu) / static_cast<float>(0xFFFFFFu); }

		float Approach(float current, float target, float rate, float dt)
		{
			return current + (target - current) * (1.0f - std::exp(-rate * dt));
		}
	}

	// =================================================================
	// Rig
	// =================================================================
	bool Rig::Load(const std::string& jsonPathUtf8, std::string& outError)
	{
		*this = Rig{};
		const std::filesystem::path path = Win32PathUtils::Utf8ToFsPath(jsonPathUtf8);
		std::ifstream ifs(path, std::ios::binary);
		if (!ifs)
		{
			outError = "puppet file not found: " + jsonPathUtf8;
			return false;
		}

		Json root;
		try { root = Json::parse(ifs, nullptr, true, true); }
		catch (const std::exception& e)
		{
			outError = std::string("puppet json parse error: ") + e.what();
			return false;
		}

		try
		{
			if (root.contains("canvas") && root["canvas"].is_array() && root["canvas"].size() >= 2)
			{
				canvasW = root["canvas"][0].get<float>();
				canvasH = root["canvas"][1].get<float>();
			}

			for (const Json& jp : root.value("parameters", Json::array()))
			{
				ParamDef p{};
				p.id = jp.value("id", "");
				p.min = ReadFloat(jp, "min", -1.0f);
				p.max = ReadFloat(jp, "max", 1.0f);
				p.def = ReadFloat(jp, "default", 0.0f);
				if (!p.id.empty()) params.push_back(p);
			}

			// パーツ: 親が子より先に来るよう、読んだ順のまま親の番号を解決する（後ろの親は無視）。
			for (const Json& jp : root.value("parts", Json::array()))
			{
				PartDef part{};
				part.id = jp.value("id", "");
				part.texture = jp.value("texture", "");
				part.order = jp.value("order", 0);
				part.opacity = ReadFloat(jp, "opacity", 1.0f);
				const std::string parent = jp.value("parent", "");
				if (!parent.empty()) part.parent = FindPart(parent);
				if (jp.contains("rect") && jp["rect"].size() >= 4)
				{
					part.cx = jp["rect"][0].get<float>(); part.cy = jp["rect"][1].get<float>();
					part.w = jp["rect"][2].get<float>(); part.h = jp["rect"][3].get<float>();
				}
				if (jp.contains("uv") && jp["uv"].is_array() && jp["uv"].size() >= 4)
				{
					part.u0 = jp["uv"][0].get<float>(); part.v0 = jp["uv"][1].get<float>();
					part.u1 = jp["uv"][2].get<float>(); part.v1 = jp["uv"][3].get<float>();
				}
				part.px = part.cx; part.py = part.cy;
				if (jp.contains("pivot") && jp["pivot"].size() >= 2)
				{
					part.px = jp["pivot"][0].get<float>(); part.py = jp["pivot"][1].get<float>();
				}
				if (jp.contains("grid") && jp["grid"].size() >= 2)
				{
					part.cols = std::clamp(jp["grid"][0].get<int>(), 1, 32);
					part.rows = std::clamp(jp["grid"][1].get<int>(), 1, 32);
				}
				for (const Json& jk : jp.value("keys", Json::array()))
				{
					ParamKey key{};
					key.param = FindParam(jk.value("param", ""));
					if (key.param < 0) continue;
					for (const Json& v : jk.value("values", Json::array())) key.values.push_back(v.get<float>());
					for (const Json& f : jk.value("frames", Json::array())) key.frames.push_back(ReadFrame(f));
					if (key.values.empty() || key.values.size() != key.frames.size()) continue;
					part.keys.push_back(std::move(key));
				}
				if (!part.id.empty()) parts.push_back(std::move(part));
			}

			for (const Json& jp : root.value("physics", Json::array()))
			{
				PhysicsDef ph{};
				ph.output = FindParam(jp.value("output", ""));
				ph.stiffness = ReadFloat(jp, "stiffness", 60.0f);
				ph.damping = ReadFloat(jp, "damping", 7.0f);
				ph.gain = ReadFloat(jp, "gain", 1.0f);
				for (const Json& in : jp.value("inputs", Json::array()))
				{
					if (!in.is_array() || in.size() < 2) continue;
					const int p = FindParam(in[0].get<std::string>());
					if (p >= 0) ph.inputs.emplace_back(p, in[1].get<float>());
				}
				if (ph.output >= 0 && !ph.inputs.empty()) physics.push_back(std::move(ph));
			}

			for (const Json& jm : root.value("motions", Json::array()))
			{
				MotionDef m{};
				m.name = jm.value("name", "");
				m.duration = (std::max)(ReadFloat(jm, "duration", 1.0f), 0.01f);
				m.loop = jm.value("loop", false);
				m.fade = (std::max)(ReadFloat(jm, "fade", 0.15f), 0.0f);
				if (jm.contains("curves") && jm["curves"].is_object())
				{
					for (auto it = jm["curves"].begin(); it != jm["curves"].end(); ++it)
					{
						MotionCurve curve{};
						curve.param = FindParam(it.key());
						if (curve.param < 0) continue;
						for (const Json& pt : it.value())
						{
							if (pt.is_array() && pt.size() >= 2) curve.points.emplace_back(pt[0].get<float>(), pt[1].get<float>());
						}
						if (!curve.points.empty()) m.curves.push_back(std::move(curve));
					}
				}
				if (!m.name.empty()) motions.push_back(std::move(m));
			}

			for (const Json& je : root.value("expressions", Json::array()))
			{
				ExpressionDef e{};
				e.name = je.value("name", "");
				if (je.contains("values") && je["values"].is_object())
				{
					for (auto it = je["values"].begin(); it != je["values"].end(); ++it)
					{
						const int p = FindParam(it.key());
						if (p >= 0) e.values.emplace_back(p, it.value().get<float>());
					}
				}
				if (!e.name.empty()) expressions.push_back(std::move(e));
			}
		}
		catch (const std::exception& e)
		{
			outError = std::string("puppet json read error: ") + e.what();
			return false;
		}

		// 描く順
		m_drawOrder.resize(parts.size());
		for (size_t i = 0; i < parts.size(); ++i) m_drawOrder[i] = static_cast<int>(i);
		std::stable_sort(m_drawOrder.begin(), m_drawOrder.end(), [this](int a, int b)
			{
				return parts[static_cast<size_t>(a)].order < parts[static_cast<size_t>(b)].order;
			});

		// テクスチャ（JSON と同じフォルダから）。同じファイル（アトラス）は一度だけ読み、パーツで共有する。
		const std::filesystem::path dir = path.parent_path();
		m_textures.assign(parts.size(), nullptr);
		std::vector<std::pair<std::string, std::shared_ptr<Texture>>> loaded;
		for (size_t i = 0; i < parts.size(); ++i)
		{
			const std::string& name = parts[i].texture;
			if (name.empty()) continue;
			const auto hit = std::find_if(loaded.begin(), loaded.end(), [&](const auto& e) { return e.first == name; });
			if (hit != loaded.end()) { m_textures[i] = hit->second; continue; }
			std::shared_ptr<Texture> tex;
			try { tex = AssetsDX12::Instance().LoadTexture(dir / Win32PathUtils::Utf8ToFsPath(name), true); }
			catch (...) { tex.reset(); }
			if (!tex) outError += "texture load failed: " + name + "\n";
			loaded.emplace_back(name, tex);
			m_textures[i] = tex;
		}

		m_loaded = !parts.empty();
		if (!m_loaded && outError.empty()) outError = "puppet has no parts";
		return m_loaded;
	}

	int Rig::FindParam(std::string_view id) const
	{
		for (size_t i = 0; i < params.size(); ++i) if (params[i].id == id) return static_cast<int>(i);
		return -1;
	}

	int Rig::FindPart(std::string_view id) const
	{
		for (size_t i = 0; i < parts.size(); ++i) if (parts[i].id == id) return static_cast<int>(i);
		return -1;
	}

	const MotionDef* Rig::FindMotion(std::string_view name) const
	{
		for (const MotionDef& m : motions) if (m.name == name) return &m;
		return nullptr;
	}

	const ExpressionDef* Rig::FindExpression(std::string_view name) const
	{
		for (const ExpressionDef& e : expressions) if (e.name == name) return &e;
		return nullptr;
	}

	// =================================================================
	// Pose
	// =================================================================
	void Pose::Evaluate(const Rig& rig, const std::vector<float>& values)
	{
		vertices.clear();
		indices.clear();
		items.clear();
		const size_t partCount = rig.parts.size();
		if (partCount == 0) return;

		std::vector<Affine> worlds(partCount);
		std::vector<float> opacities(partCount, 1.0f);
		std::vector<KeyFrame> deforms(partCount);

		// 親 → 子の順に、変形を積み上げる。
		for (size_t i = 0; i < partCount; ++i)
		{
			const PartDef& part = rig.parts[i];
			KeyFrame acc{};
			for (const ParamKey& key : part.keys)
			{
				const float v = (key.param >= 0 && static_cast<size_t>(key.param) < values.size()) ? values[static_cast<size_t>(key.param)] : 0.0f;
				const KeyFrame f = SampleKey(key, v);
				acc.x += f.x; acc.y += f.y; acc.rot += f.rot;
				acc.sx *= f.sx; acc.sy *= f.sy; acc.opacity *= f.opacity;
				acc.skewX += f.skewX; acc.bendX += f.bendX; acc.bendY += f.bendY;
			}
			deforms[i] = acc;

			const Affine local =
				Affine::Translate(part.px + acc.x, part.py + acc.y) *
				Affine::Rotate(acc.rot) *
				Affine::Scale(acc.sx, acc.sy) *
				Affine::Translate(-part.px, -part.py);
			const bool hasParent = part.parent >= 0 && static_cast<size_t>(part.parent) < i;
			worlds[i] = hasParent ? worlds[static_cast<size_t>(part.parent)] * local : local;
			opacities[i] = std::clamp((hasParent ? opacities[static_cast<size_t>(part.parent)] : 1.0f) * part.opacity * acc.opacity, 0.0f, 1.0f);
		}

		// 描く順にメッシュを作る。
		for (int index : rig.DrawOrder())
		{
			const size_t i = static_cast<size_t>(index);
			const PartDef& part = rig.parts[i];
			if (part.texture.empty() || !rig.PartTexture(index)) continue;
			const float alpha = opacities[i];
			if (alpha <= 0.003f || !(part.w > 0.0f) || !(part.h > 0.0f)) continue;

			const KeyFrame& df = deforms[i];
			const Affine& world = worlds[i];
			const uint32_t base = static_cast<uint32_t>(vertices.size());
			const int cols = part.cols, rows = part.rows;
			for (int r = 0; r <= rows; ++r)
			{
				const float v = static_cast<float>(r) / static_cast<float>(rows);
				for (int c = 0; c <= cols; ++c)
				{
					const float u = static_cast<float>(c) / static_cast<float>(cols);
					float lx = part.cx - part.w * 0.5f + part.w * u;
					float ly = part.cy + part.h * 0.5f - part.h * v;
					const float dx = (lx - part.px) / part.w;
					const float dy = (ly - part.py) / part.h;
					lx += df.skewX * dy + df.bendX * dy * dy;
					ly += df.bendY * dx * dx;
					Vertex vert{};
					world.Apply(lx, ly, vert.x, vert.y);
					vert.u = part.u0 + (part.u1 - part.u0) * u;
					vert.v = part.v0 + (part.v1 - part.v0) * v;
					vert.alpha = alpha;
					vertices.push_back(vert);
				}
			}

			DrawItem item{};
			item.part = index;
			item.firstIndex = static_cast<uint32_t>(indices.size());
			const uint32_t stride = static_cast<uint32_t>(cols + 1);
			for (int r = 0; r < rows; ++r)
			{
				for (int c = 0; c < cols; ++c)
				{
					const uint32_t i0 = base + static_cast<uint32_t>(r) * stride + static_cast<uint32_t>(c);
					const uint32_t i1 = i0 + 1, i2 = i0 + stride, i3 = i2 + 1;
					indices.insert(indices.end(), { i0, i1, i2, i1, i3, i2 });
				}
			}
			item.indexCount = static_cast<uint32_t>(indices.size()) - item.firstIndex;
			items.push_back(item);
		}
	}

	// =================================================================
	// Controller
	// =================================================================
	void Controller::Bind(const Rig& rig)
	{
		*this = Controller{};
		m_rig = &rig;
		const size_t n = rig.params.size();
		m_values.assign(n, 0.0f);
		m_additive.assign(n, 0.0f);
		m_expressionValue.assign(n, 0.0f);
		m_expressionTarget.assign(n, 0.0f);
		m_physics.assign(rig.physics.size(), PhysicsState{});
		m_pAngleX = rig.FindParam("AngleX");
		m_pAngleY = rig.FindParam("AngleY");
		m_pEyeBallX = rig.FindParam("EyeBallX");
		m_pEyeBallY = rig.FindParam("EyeBallY");
		m_pEyeOpenL = rig.FindParam("EyeOpenL");
		m_pEyeOpenR = rig.FindParam("EyeOpenR");
		m_pMouthOpen = rig.FindParam("MouthOpen");
		m_pBreath = rig.FindParam("Breath");
		for (size_t i = 0; i < n; ++i) m_values[i] = rig.params[i].def;
	}

	void Controller::SetExpression(std::string_view name)
	{
		if (!m_rig || m_expression == name) return;
		m_expression = std::string(name);
		std::fill(m_expressionTarget.begin(), m_expressionTarget.end(), 0.0f);
		if (const ExpressionDef* e = m_rig->FindExpression(name))
		{
			for (const auto& [param, value] : e->values) m_expressionTarget[static_cast<size_t>(param)] = value;
		}
	}

	void Controller::PlayMotion(std::string_view name, bool restart)
	{
		if (!m_rig) return;
		const MotionDef* def = m_rig->FindMotion(name);
		if (!def) return;
		for (ActiveMotion& m : m_motions)
		{
			if (m.def != def) continue;
			if (restart || m.stopping) { m.time = 0.0f; m.stopping = false; }
			return;
		}
		m_motions.push_back(ActiveMotion{ def, 0.0f, false, 0.0f });
	}

	void Controller::StopMotion(std::string_view name)
	{
		for (ActiveMotion& m : m_motions)
		{
			if (m.def && m.def->name == name && !m.stopping) { m.stopping = true; m.stopTime = 0.0f; }
		}
	}

	bool Controller::IsMotionPlaying(std::string_view name) const
	{
		for (const ActiveMotion& m : m_motions) if (m.def && m.def->name == name && !m.stopping) return true;
		return false;
	}

	void Controller::AddParam(int param, float value)
	{
		if (param >= 0 && static_cast<size_t>(param) < m_additive.size()) m_additive[static_cast<size_t>(param)] += value;
	}

	void Controller::AddParam(std::string_view id, float value)
	{
		if (m_rig) AddParam(m_rig->FindParam(id), value);
	}

	float Controller::SampleCurve(const MotionCurve& curve, float t) const
	{
		const auto& pts = curve.points;
		if (pts.empty()) return 0.0f;
		if (t <= pts.front().first) return pts.front().second;
		if (t >= pts.back().first) return pts.back().second;
		for (size_t i = 1; i < pts.size(); ++i)
		{
			if (t > pts[i].first) continue;
			const float span = pts[i].first - pts[i - 1].first;
			float k = span > 1.0e-6f ? (t - pts[i - 1].first) / span : 1.0f;
			k = k * k * (3.0f - 2.0f * k); // キーの間はなめらかに
			return pts[i - 1].second + (pts[i].second - pts[i - 1].second) * k;
		}
		return pts.back().second;
	}

	void Controller::ApplyBlink(float dt)
	{
		// 2〜5秒おきにまばたき。ときどき2回続ける。
		if (m_blinkPhase < 0.0f)
		{
			m_blinkTimer -= dt;
			if (m_blinkTimer <= 0.0f)
			{
				m_blinkPhase = 0.0f;
				m_blinkTimer = 2.0f + 3.0f * Random01(m_seed);
				if (Random01(m_seed) < 0.2f) m_blinkTimer = 0.25f;
			}
			m_blink = 1.0f;
			return;
		}
		m_blinkPhase += dt;
		constexpr float kClose = 0.06f, kHold = 0.04f, kOpen = 0.10f;
		if (m_blinkPhase < kClose) m_blink = 1.0f - m_blinkPhase / kClose;
		else if (m_blinkPhase < kClose + kHold) m_blink = 0.0f;
		else if (m_blinkPhase < kClose + kHold + kOpen) m_blink = (m_blinkPhase - kClose - kHold) / kOpen;
		else { m_blink = 1.0f; m_blinkPhase = -1.0f; }
	}

	void Controller::Update(float dt)
	{
		if (!m_rig) return;
		dt = std::clamp(std::isfinite(dt) ? dt : 0.0f, 0.0f, 0.1f);
		m_time += dt;
		const auto& params = m_rig->params;
		const size_t n = params.size();
		if (m_values.size() != n) return;

		for (size_t i = 0; i < n; ++i) m_values[i] = params[i].def;
		const auto add = [&](int p, float v) { if (p >= 0) m_values[static_cast<size_t>(p)] += v; };

		// 呼吸
		if (m_pBreath >= 0) m_values[static_cast<size_t>(m_pBreath)] = 0.5f + 0.5f * std::sin(m_time * 6.2831853f / 3.2f);

		// 視線と顔の向き。目が先に動き、顔があとから付いて来る。
		m_eyeX = Approach(m_eyeX, std::clamp(m_lookX, -1.0f, 1.0f), 14.0f, dt);
		m_eyeY = Approach(m_eyeY, std::clamp(m_lookY, -1.0f, 1.0f), 14.0f, dt);
		m_angleX = Approach(m_angleX, std::clamp(m_lookX, -1.0f, 1.0f) * 0.85f, 5.0f, dt);
		m_angleY = Approach(m_angleY, std::clamp(m_lookY, -1.0f, 1.0f) * 0.85f, 5.0f, dt);
		add(m_pEyeBallX, m_eyeX);
		add(m_pEyeBallY, m_eyeY);
		add(m_pAngleX, m_angleX);
		add(m_pAngleY, m_angleY);

		// 口パク: いくつかの波を重ねて、しゃべっているように不規則に開け閉めする。
		float mouthTarget = 0.0f;
		if (m_talking)
		{
			const float w = std::sin(m_time * 15.0f) * 0.5f + std::sin(m_time * 9.3f + 1.3f) * 0.35f + std::sin(m_time * 23.0f) * 0.15f;
			mouthTarget = std::clamp(0.25f + w * 0.85f, 0.0f, 1.0f);
		}
		m_mouth = Approach(m_mouth, mouthTarget, 30.0f, dt);
		add(m_pMouthOpen, m_mouth);

		// 表情
		for (size_t i = 0; i < n; ++i)
		{
			m_expressionValue[i] = Approach(m_expressionValue[i], m_expressionTarget[i], 9.0f, dt);
			m_values[i] += m_expressionValue[i];
		}

		// モーション
		for (ActiveMotion& m : m_motions)
		{
			m.time += dt;
			if (m.stopping) m.stopTime += dt;
			const MotionDef& def = *m.def;
			float t = m.time;
			if (def.loop) t = std::fmod(t, def.duration);
			float weight = def.fade > 0.0f ? std::clamp(m.time / def.fade, 0.0f, 1.0f) : 1.0f;
			if (!def.loop && def.fade > 0.0f) weight = (std::min)(weight, std::clamp((def.duration - m.time) / def.fade, 0.0f, 1.0f));
			if (m.stopping) weight *= def.fade > 0.0f ? std::clamp(1.0f - m.stopTime / def.fade, 0.0f, 1.0f) : 0.0f;
			for (const MotionCurve& c : def.curves) add(c.param, SampleCurve(c, t) * weight);
		}
		m_motions.erase(std::remove_if(m_motions.begin(), m_motions.end(), [](const ActiveMotion& m)
			{
				const bool ended = !m.def->loop && m.time >= m.def->duration;
				const bool stopped = m.stopping && m.stopTime >= m.def->fade;
				return ended || stopped;
			}), m_motions.end());

		// 呼んだ側が足した値
		for (size_t i = 0; i < n; ++i)
		{
			m_values[i] += m_additive[i];
			m_additive[i] = 0.0f;
		}

		// まばたきは目の開きへ掛ける
		ApplyBlink(dt);
		if (m_pEyeOpenL >= 0) m_values[static_cast<size_t>(m_pEyeOpenL)] *= m_blink;
		if (m_pEyeOpenR >= 0) m_values[static_cast<size_t>(m_pEyeOpenR)] *= m_blink;

		// 揺れもの（入力は上で決まった値を使う）
		for (size_t i = 0; i < m_rig->physics.size(); ++i)
		{
			const PhysicsDef& ph = m_rig->physics[i];
			PhysicsState& st = m_physics[i];
			float target = 0.0f;
			for (const auto& [p, w] : ph.inputs) target += m_values[static_cast<size_t>(p)] * w;
			if (!st.init) { st.x = target; st.v = 0.0f; st.init = true; }
			// 半陰的オイラーで細かく刻む（ばねが固くても発散しないように）
			const int steps = 4;
			const float h = dt / static_cast<float>(steps);
			for (int k = 0; k < steps; ++k)
			{
				const float acc = -ph.stiffness * (st.x - target) - ph.damping * st.v;
				st.v += acc * h;
				st.x += st.v * h;
			}
			m_values[static_cast<size_t>(ph.output)] += (st.x - target) * ph.gain;
		}

		for (size_t i = 0; i < n; ++i)
		{
			const float lo = (std::min)(params[i].min, params[i].max);
			const float hi = (std::max)(params[i].min, params[i].max);
			m_values[i] = std::clamp(std::isfinite(m_values[i]) ? m_values[i] : params[i].def, lo, hi);
		}
	}
}
