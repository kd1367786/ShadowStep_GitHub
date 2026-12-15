#include "Pch.h"
#include "Scr/Common/Physics/sys_CollisionNode2D.h"

#include "Scr/Common/Ui/cmp_SettingList2D.h"
#include "Scr/Common/Ui/sys_ScrollView2D.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Platform/Win32AppWindow.h"

namespace
{
	static float ClampF(float v, float lo, float hi)
	{
		return (v < lo) ? lo : ((v > hi) ? hi : v);
	}

	static float LengthSq2(const DirectX::XMFLOAT2& v)
	{
		return v.x * v.x + v.y * v.y;
	}

	static DirectX::XMFLOAT2 Sub2(const DirectX::XMFLOAT2& a, const DirectX::XMFLOAT2& b)
	{
		return { a.x - b.x, a.y - b.y };
	}

	static bool IsSprite2DSpace(const ECS::sys_CollisionNode2D::Item& item)
	{
		return item.plane == ECS::CollisionNode2DPlane::XY;
	}

	static bool ResolveMousePositionForCollision2D(ImVec2& out)
	{
		if (ImGui::GetCurrentContext())
		{
			// GameScreenのViewportRectはImGuiのスクリーン座標系で保存されている。
			// 先にScreenToClientへ変換すると、遷移後やDocking中にViewportRectと座標系がずれて
			// 2DボタンのHitTestが外れることがあるため、ImGui座標を優先する。
			out = ImGui::GetIO().MousePos;
			return std::isfinite(out.x) && std::isfinite(out.y);
		}

#if defined(_WIN32)
		POINT p = MOUSE.GetScreenPosition();
		if (HWND hWnd = Win32AppWindow::GetMainWindow())
		{
			if (::ScreenToClient(hWnd, &p))
			{
				out = ImVec2(static_cast<float>(p.x), static_cast<float>(p.y));
				return std::isfinite(out.x) && std::isfinite(out.y);
			}
		}
#endif

		out = ImVec2(-FLT_MAX, -FLT_MAX);
		return false;
	}

	static bool IsAppWindowForegroundForCollision2D()
	{
#if defined(_WIN32)
		HWND hWnd = Win32AppWindow::GetMainWindow();
		if (!hWnd) return true;
		HWND foreground = ::GetForegroundWindow();
		return foreground == hWnd || ::IsChild(hWnd, foreground);
#else
		return true;
#endif
	}

	static bool IsValidDebugViewportRect(const ECS::sys_CollisionNode2D::DebugViewport& viewport)
	{
		return viewport.valid &&
			std::isfinite(viewport.x) &&
			std::isfinite(viewport.y) &&
			std::isfinite(viewport.width) &&
			std::isfinite(viewport.height) &&
			viewport.width > 1.0f &&
			viewport.height > 1.0f;
	}

	static bool IsValidDebugViewportForDraw(const ECS::sys_CollisionNode2D::DebugViewport& viewport)
	{
		return IsValidDebugViewportRect(viewport) && viewport.drawList != nullptr;
	}

	static ECS::sys_CollisionNode2D::Aabb2 MakeCollisionNode2DBroadphaseAabb(const ECS::sys_CollisionNode2D::Item& item)
	{
		float hx = item.halfSize.x;
		float hy = item.halfSize.y;
		if (item.type == ECS::CollisionNode2DShapeType::Circle)
		{
			hx = item.radius;
			hy = item.radius;
		}
		else if (item.type == ECS::CollisionNode2DShapeType::Point)
		{
			hx = 0.001f;
			hy = 0.001f;
		}

		hx = std::max(0.001f, std::abs(hx));
		hy = std::max(0.001f, std::abs(hy));
		return {
			{ item.center.x - hx, item.center.y - hy },
			{ item.center.x + hx, item.center.y + hy }
		};
	}

	static float ChooseCollisionNode2DCellSize(const std::vector<ECS::sys_CollisionNode2D::Item>& nodes,
		const std::vector<ECS::sys_CollisionNode2D::Item>& colliders)
	{
		float sumDiameter = 0.0f;
		int count = 0;
		auto accumulate = [&](const std::vector<ECS::sys_CollisionNode2D::Item>& items)
		{
			for (const auto& item : items)
			{
				if (!std::isfinite(item.center.x) || !std::isfinite(item.center.y)) continue;
				const auto a = MakeCollisionNode2DBroadphaseAabb(item);
				const float dx = std::max(0.001f, a.max.x - a.min.x);
				const float dy = std::max(0.001f, a.max.y - a.min.y);
				sumDiameter += std::max(dx, dy);
				++count;
			}
		};
		accumulate(nodes);
		accumulate(colliders);

		if (count <= 0) return 64.0f;
		const float averageDiameter = sumDiameter / static_cast<float>(count);
		return std::clamp(averageDiameter * 2.0f, 1.0f, 512.0f);
	}

	static int CollisionNode2DCellCoord(float v, float cellSize)
	{
		if (!std::isfinite(v) || !std::isfinite(cellSize) || cellSize <= 0.0f) return 0;
		return static_cast<int>(std::floor(v / cellSize));
	}

	static uint64_t CollisionNode2DCellKey(ECS::CollisionNode2DPlane plane, int x, int y)
	{
		uint64_t h = 1469598103934665603ull;
		auto mix = [&](uint32_t v)
		{
			for (int i = 0; i < 4; ++i)
			{
				h ^= static_cast<uint64_t>((v >> (i * 8)) & 0xFFu);
				h *= 1099511628211ull;
			}
		};
		mix(static_cast<uint32_t>(plane));
		mix(static_cast<uint32_t>(x));
		mix(static_cast<uint32_t>(y));
		return h;
	}

	static bool CollisionNode2DCellRange(const ECS::sys_CollisionNode2D::Aabb2& aabb, float cellSize,
		int& minX, int& maxX, int& minY, int& maxY)
	{
		minX = CollisionNode2DCellCoord(aabb.min.x, cellSize);
		maxX = CollisionNode2DCellCoord(aabb.max.x, cellSize);
		minY = CollisionNode2DCellCoord(aabb.min.y, cellSize);
		maxY = CollisionNode2DCellCoord(aabb.max.y, cellSize);
		const int64_t sx = static_cast<int64_t>(maxX) - static_cast<int64_t>(minX) + 1;
		const int64_t sy = static_cast<int64_t>(maxY) - static_cast<int64_t>(minY) + 1;
		return sx > 0 && sy > 0 && (sx * sy) <= 128;
	}

	static void AddUniqueNode2DCandidate(std::vector<size_t>& candidates, std::vector<uint32_t>& candidateMarks, uint32_t mark, size_t index)
	{
		if (index >= candidateMarks.size()) return;
		if (candidateMarks[index] == mark) return;
		candidateMarks[index] = mark;
		candidates.push_back(index);
	}
}

Math::Matrix ECS::sys_CollisionNode2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
{
	(void)e;
	if (depth > 64) return tr.world;

	Math::Matrix parentWorld = Math::Matrix::Identity;
	if (tr.hasParent && tr.parent.IsValid() && world.IsAlive(tr.parent))
	{
		if (const auto* parent = world.Get<TransformComponent>(tr.parent))
		{
			parentWorld = BuildFreshTransformWorldMatrix(world, tr.parent, *parent, depth + 1);
		}
	}
	return tr.transform.GetLocalMatrixSM() * parentWorld;
}

Math::Matrix ECS::sys_CollisionNode2D::ResolveColliderWorldMatrix(World& world, Entity e, const TransformComponent& tr)
{
	DirectX::XMMATRIX m = static_cast<DirectX::XMMATRIX>(BuildFreshTransformWorldMatrix(world, e, tr));
	if (const auto* sr = world.Get<cmp_SpriteRenderer>(e))
	{
		DirectX::XMMATRIX spriteLocal = DirectX::XMMatrixIdentity();
		if (sr->hasRect)
		{
			spriteLocal = DirectX::XMMatrixTranslation(sr->rect.x, sr->rect.y, 0.0f);
		}
		m = spriteLocal * sr->world * m;
	}
	return Math::Matrix(m);
}

namespace
{
	static Math::Matrix RemovePlaneScaleForCollisionNode2D(const Math::Matrix& world, ECS::CollisionNode2DPlane plane)
	{
		Math::Vector3 scale{};
		Math::Quaternion rotation{};
		Math::Vector3 translation{};

		// DirectX::SimpleMath::Matrix::Decompose は const メンバー関数ではないため、
		// const参照の world から直接呼ぶと C2662 になる。
		Math::Matrix decomposableWorld = world;
		if (!decomposableWorld.Decompose(scale, rotation, translation))
		{
			return world;
		}

		const float signX = (scale.x < 0.0f) ? -1.0f : 1.0f;
		const float signY = (scale.y < 0.0f) ? -1.0f : 1.0f;
		const float signZ = (scale.z < 0.0f) ? -1.0f : 1.0f;

		if (plane == ECS::CollisionNode2DPlane::XZ)
		{
			return Math::Matrix::CreateScale(signX, scale.y, signZ) *
				Math::Matrix::CreateFromQuaternion(rotation) *
				Math::Matrix::CreateTranslation(translation);
		}

		return Math::Matrix::CreateScale(signX, signY, scale.z) *
			Math::Matrix::CreateFromQuaternion(rotation) *
			Math::Matrix::CreateTranslation(translation);
	}
}

void ECS::sys_CollisionNode2D::CollectNodeItems(World& world, std::vector<Item>& items, bool clearRuntime, bool includeInactive)
{
	items.clear();
	items.reserve(64);

	world.View<cmp_CollisionNode2D>([&](Entity e, cmp_CollisionNode2D& node)
		{
			if (node.cues.empty())
			{
				if (clearRuntime) node.runtimeStatus = "Collision2D Cueがありません。";
				return;
			}

			if (!node.enabled)
			{
				if (clearRuntime)
				{
					node.runtimeStatus = "CollisionNode2Dが無効です。";
					for (auto& cue : node.cues)
					{
						cue.runtimePointerHoverPrev = cue.runtimePointerHover;
						cue.runtimePointerHover = false;
						cue.runtimeOverlaps.clear();
						cue.runtimeOverlapCount = 0;
						cue.runtimeOverlapping = false;
						cue.runtimeStatus = "CollisionNode2Dが無効です。";
					}
				}
				if (!includeInactive) return;
			}

			const TransformComponent* tr = world.Get<TransformComponent>(e);
			if (!tr)
			{
				if (clearRuntime)
				{
					node.runtimeStatus = "TransformComponentが無いため、CollisionNode2Dを更新できません。";
					for (auto& cue : node.cues)
					{
						cue.runtimeStatus = node.runtimeStatus;
					}
				}
				return;
			}

			const Math::Matrix worldM = ResolveColliderWorldMatrix(world, e, *tr);

			for (auto& cue : node.cues)
			{
				if (cue.requestStart)
				{
					cue.active = true;
					cue.requestStart = false;
				}
				if (cue.requestStop)
				{
					cue.active = false;
					cue.requestStop = false;
				}

				if (clearRuntime)
				{
					cue.runtimeOverlaps.clear();
					cue.runtimeOverlapCount = 0;
					cue.runtimeOverlapping = false;
				}

				if (!node.enabled || !cue.enabled)
				{
					if (clearRuntime)
					{
						cue.runtimePointerHoverPrev = cue.runtimePointerHover;
						cue.runtimePointerHover = false;
						cue.runtimeStatus = !node.enabled ? "CollisionNode2Dが無効です。" : "Collision2D Cueが無効です。";
					}
					if (!includeInactive) continue;
				}
				if (!cue.active)
				{
					if (clearRuntime)
					{
						cue.runtimePointerHoverPrev = cue.runtimePointerHover;
						cue.runtimePointerHover = false;
						cue.runtimeStatus = "Collision2D Cueが停止中です。";
					}
					if (!includeInactive) continue;
				}

				Item item{};
				item.entity = e;
				item.node = &node;
				item.cue = &cue;
				item.cueName = cue.name;
				item.plane = cue.plane;
				item.type = cue.shape.type;

				const Math::Matrix offsetWorld = cue.scaleLocalOffsetByTransform
					? worldM
					: RemovePlaneScaleForCollisionNode2D(worldM, cue.plane);
				item.center3D = TransformLocalOffset(offsetWorld, cue.plane, cue.shape.localOffset);
				item.center = ProjectPoint(cue.plane, item.center3D);

				const DirectX::XMFLOAT2 transformScale = ExtractPlaneScale(worldM, cue.plane);
				const DirectX::XMFLOAT2 scale = cue.scaleShapeSizeByTransform
					? DirectX::XMFLOAT2{ transformScale.x, transformScale.y }
					: DirectX::XMFLOAT2{ 1.0f, 1.0f };
				item.halfSize = {
					std::max(0.001f, std::abs(cue.shape.halfSize.x * scale.x)),
					std::max(0.001f, std::abs(cue.shape.halfSize.y * scale.y))
				};
				item.radius = std::max(0.001f, cue.shape.radius * std::max(std::abs(scale.x), std::abs(scale.y)));
				item.group = cue.group;
				item.mask = cue.mask;
				item.typeMask = cue.typeMask;
				item.targetTypeMask = cue.targetTypeMask;
				items.push_back(item);
			}
		});
}

bool ECS::sys_CollisionNode2D::HitTestGamePoint(World& world, Entity e, std::string_view cueName, const DirectX::XMFLOAT2& gamePoint)
{
	std::vector<Item> items;
	CollectNodeItems(world, items, false, false);

	for (const auto& item : items)
	{
		if (!(item.entity == e)) continue;
		if (!cueName.empty() && item.cueName != cueName) continue;

		const DirectX::XMFLOAT2 p = (item.plane == CollisionNode2DPlane::XZ)
			? DirectX::XMFLOAT2{ gamePoint.x, gamePoint.y }
			: gamePoint;

		if (item.type == CollisionNode2DShapeType::Rect)
		{
			const float hx = std::max(0.001f, std::abs(item.halfSize.x));
			const float hy = std::max(0.001f, std::abs(item.halfSize.y));
			if (p.x >= item.center.x - hx && p.x <= item.center.x + hx &&
				p.y >= item.center.y - hy && p.y <= item.center.y + hy)
			{
				return true;
			}
			continue;
		}

		if (item.type == CollisionNode2DShapeType::Circle)
		{
			const float r = std::max(0.001f, std::abs(item.radius));
			const float dx = p.x - item.center.x;
			const float dy = p.y - item.center.y;
			if ((dx * dx + dy * dy) <= (r * r)) return true;
			continue;
		}

		const float px = std::max(0.001f, std::abs(item.halfSize.x));
		const float py = std::max(0.001f, std::abs(item.halfSize.y));
		if (std::abs(p.x - item.center.x) <= px && std::abs(p.y - item.center.y) <= py)
		{
			return true;
		}
	}

	return false;
}

void ECS::sys_CollisionNode2D::CollectColliderItems(World& world, std::vector<Item>& items)
{
	items.clear();
	items.reserve(128);

	world.View<cmp_Collider2D>([&](Entity e, cmp_Collider2D& col)
		{
			if (!col.enabled) return;
			const TransformComponent* tr = world.Get<TransformComponent>(e);
			if (!tr) return;

			const Math::Matrix worldM = ResolveColliderWorldMatrix(world, e, *tr);
			Item item{};
			item.entity = e;
			item.collider = &col;
			item.plane = static_cast<CollisionNode2DPlane>(static_cast<int>(col.plane));
			item.type = static_cast<CollisionNode2DShapeType>(static_cast<int>(col.shape.type));
			item.center3D = TransformLocalOffset(worldM, item.plane, col.shape.localOffset);
			item.center = ProjectPoint(item.plane, item.center3D);
			const DirectX::XMFLOAT2 scale = ExtractPlaneScale(worldM, item.plane);
			item.halfSize = {
				std::max(0.001f, std::abs(col.shape.halfSize.x * scale.x)),
				std::max(0.001f, std::abs(col.shape.halfSize.y * scale.y))
			};
			item.radius = std::max(0.001f, col.shape.radius * std::max(std::abs(scale.x), std::abs(scale.y)));
			item.group = col.group;
			item.mask = col.mask;
			item.typeMask = col.typeMask;
			items.push_back(item);
		});
}

uint64_t ECS::sys_CollisionNode2D::EntityKey(Entity e)
{
	return (static_cast<uint64_t>(e.generation) << 32) ^ static_cast<uint64_t>(e.index);
}

uint64_t ECS::sys_CollisionNode2D::CueKey(Entity e, std::string_view cueName)
{
	uint64_t hash = 1469598103934665603ull;
	auto mixByte = [&](unsigned char b)
	{
		hash ^= static_cast<uint64_t>(b);
		hash *= 1099511628211ull;
	};

	const uint64_t ek = EntityKey(e);
	for (int i = 0; i < 8; ++i)
	{
		mixByte(static_cast<unsigned char>((ek >> (i * 8)) & 0xFFu));
	}
	for (char c : cueName)
	{
		mixByte(static_cast<unsigned char>(c));
	}
	return hash;
}

DirectX::XMFLOAT3 ECS::sys_CollisionNode2D::OffsetTo3D(CollisionNode2DPlane plane, const DirectX::XMFLOAT2& offset)
{
	if (plane == CollisionNode2DPlane::XZ) return { offset.x, 0.0f, offset.y };
	return { offset.x, offset.y, 0.0f };
}

DirectX::XMFLOAT3 ECS::sys_CollisionNode2D::TransformLocalOffset(const Math::Matrix& world, CollisionNode2DPlane plane, const DirectX::XMFLOAT2& offset)
{
	const DirectX::XMFLOAT3 o = OffsetTo3D(plane, offset);
	const DirectX::XMVECTOR v = DirectX::XMLoadFloat3(&o);
	const DirectX::XMMATRIX m = static_cast<DirectX::XMMATRIX>(world);
	DirectX::XMFLOAT3 out{};
	DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformCoord(v, m));
	return out;
}

DirectX::XMFLOAT2 ECS::sys_CollisionNode2D::ProjectPoint(CollisionNode2DPlane plane, const DirectX::XMFLOAT3& p)
{
	if (plane == CollisionNode2DPlane::XZ) return { p.x, p.z };
	return { p.x, p.y };
}

DirectX::XMFLOAT2 ECS::sys_CollisionNode2D::ExtractPlaneScale(const Math::Matrix& m, CollisionNode2DPlane plane)
{
	auto axisLen = [](float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); };
	const float sx = axisLen(m._11, m._12, m._13);
	const float sy = axisLen(m._21, m._22, m._23);
	const float sz = axisLen(m._31, m._32, m._33);
	if (plane == CollisionNode2DPlane::XZ) return { sx, sz };
	return { sx, sy };
}

bool ECS::sys_CollisionNode2D::PassGroupMask(const Item& node, const Item& target)
{
	if ((target.typeMask & node.targetTypeMask) == 0u) return false;
	const uint16_t ng = static_cast<uint16_t>(node.group);
	const uint16_t tg = static_cast<uint16_t>(target.group);
	const uint16_t nm = static_cast<uint16_t>(node.mask);
	const uint16_t tm = static_cast<uint16_t>(target.mask);
	return ((ng & tm) != 0u) && ((tg & nm) != 0u);
}

bool ECS::sys_CollisionNode2D::TestOverlap(const Item& a, const Item& b)
{
	auto makeAabb = [](const Item& item)
	{
		return Aabb2{
			{ item.center.x - item.halfSize.x, item.center.y - item.halfSize.y },
			{ item.center.x + item.halfSize.x, item.center.y + item.halfSize.y }
		};
	};
	auto testAabb = [](const Aabb2& x, const Aabb2& y)
	{
		return (x.min.x <= y.max.x && x.max.x >= y.min.x) &&
			   (x.min.y <= y.max.y && x.max.y >= y.min.y);
	};
	auto testPointAabb = [](const DirectX::XMFLOAT2& p, const Aabb2& aabb)
	{
		return p.x >= aabb.min.x && p.x <= aabb.max.x && p.y >= aabb.min.y && p.y <= aabb.max.y;
	};
	auto testCircleCircle = [](const DirectX::XMFLOAT2& ca, float ra, const DirectX::XMFLOAT2& cb, float rb)
	{
		const DirectX::XMFLOAT2 d = Sub2(ca, cb);
		const float r = ra + rb;
		return LengthSq2(d) <= r * r;
	};
	auto testCircleAabb = [](const DirectX::XMFLOAT2& c, float r, const Aabb2& aabb)
	{
		const DirectX::XMFLOAT2 closest{ ClampF(c.x, aabb.min.x, aabb.max.x), ClampF(c.y, aabb.min.y, aabb.max.y) };
		const DirectX::XMFLOAT2 d = Sub2(c, closest);
		return LengthSq2(d) <= r * r;
	};
	auto testPointCircle = [](const DirectX::XMFLOAT2& p, const DirectX::XMFLOAT2& c, float r)
	{
		const DirectX::XMFLOAT2 d = Sub2(p, c);
		return LengthSq2(d) <= r * r;
	};

	if (a.type == CollisionNode2DShapeType::Point && b.type == CollisionNode2DShapeType::Point)
	{
		const DirectX::XMFLOAT2 d = Sub2(a.center, b.center);
		return LengthSq2(d) <= 0.000001f;
	}
	if (a.type == CollisionNode2DShapeType::Point)
	{
		if (b.type == CollisionNode2DShapeType::Circle) return testPointCircle(a.center, b.center, b.radius);
		return testPointAabb(a.center, makeAabb(b));
	}
	if (b.type == CollisionNode2DShapeType::Point)
	{
		if (a.type == CollisionNode2DShapeType::Circle) return testPointCircle(b.center, a.center, a.radius);
		return testPointAabb(b.center, makeAabb(a));
	}
	if (a.type == CollisionNode2DShapeType::Circle && b.type == CollisionNode2DShapeType::Circle)
	{
		return testCircleCircle(a.center, a.radius, b.center, b.radius);
	}
	if (a.type == CollisionNode2DShapeType::Circle && b.type == CollisionNode2DShapeType::Rect)
	{
		return testCircleAabb(a.center, a.radius, makeAabb(b));
	}
	if (a.type == CollisionNode2DShapeType::Rect && b.type == CollisionNode2DShapeType::Circle)
	{
		return testCircleAabb(b.center, b.radius, makeAabb(a));
	}
	return testAabb(makeAabb(a), makeAabb(b));
}

static bool PointInTriangle2D(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c)
{
	const float d1 = (p.x - b.x) * (a.y - b.y) - (a.x - b.x) * (p.y - b.y);
	const float d2 = (p.x - c.x) * (b.y - c.y) - (b.x - c.x) * (p.y - c.y);
	const float d3 = (p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y);
	const bool hasNeg = (d1 < 0.0f) || (d2 < 0.0f) || (d3 < 0.0f);
	const bool hasPos = (d1 > 0.0f) || (d2 > 0.0f) || (d3 > 0.0f);
	return !(hasNeg && hasPos);
}

static bool PointInQuad2D(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c, const ImVec2& d)
{
	return PointInTriangle2D(p, a, b, c) || PointInTriangle2D(p, a, c, d);
}

static DirectX::XMFLOAT2 SpriteViewportScale2D(const ECS::sys_CollisionNode2D::DebugViewport& viewport)
{
	const float rtW = Sprite2DCanvas::Width();
	const float rtH = Sprite2DCanvas::Height();
	const float sx = (rtW > 1.0f) ? (viewport.width / rtW) : 1.0f;
	const float sy = (rtH > 1.0f) ? (viewport.height / rtH) : sx;
	return { sx, sy };
}

static bool ColliderPointToScreen2D(const ECS::sys_CollisionNode2D::DebugViewport& viewport, const DirectX::XMFLOAT2& p, ImVec2& out)
{
	if (!viewport.valid) return false;
	const DirectX::XMFLOAT2 scale = SpriteViewportScale2D(viewport);
	out.x = viewport.x + viewport.width * 0.5f + p.x * scale.x;
	out.y = viewport.y + viewport.height * 0.5f - p.y * scale.y;
	return std::isfinite(out.x) && std::isfinite(out.y);
}

static bool WorldToScreen2D(const DirectX::XMFLOAT3& worldPos, const Camera& camera, const ECS::sys_CollisionNode2D::DebugViewport& viewport, ImVec2& out)
{
	using namespace DirectX;
	const XMVECTOR p = XMLoadFloat3(&worldPos);
	const XMMATRIX vp = camera.GetCameraViewMatrix() * camera.GetProjMatrix();
	const XMVECTOR clip = XMVector3TransformCoord(p, vp);
	XMFLOAT3 ndc{};
	XMStoreFloat3(&ndc, clip);
	if (!std::isfinite(ndc.x) || !std::isfinite(ndc.y) || !std::isfinite(ndc.z)) return false;
	if (ndc.z < 0.0f || ndc.z > 1.0f) return false;
	out.x = viewport.x + (ndc.x * 0.5f + 0.5f) * viewport.width;
	out.y = viewport.y + (-ndc.y * 0.5f + 0.5f) * viewport.height;
	return std::isfinite(out.x) && std::isfinite(out.y);
}

static DirectX::XMFLOAT3 PlanePointToWorld2D(ECS::CollisionNode2DPlane plane, const ECS::sys_CollisionNode2D::Item& item, float x, float y)
{
	if (plane == ECS::CollisionNode2DPlane::XZ) return { x, item.center3D.y, y };
	return { x, y, item.center3D.z };
}

static bool ItemPointToScreen2D(const ECS::sys_CollisionNode2D::Item& item, const Camera* camera, const ECS::sys_CollisionNode2D::DebugViewport& viewport, const DirectX::XMFLOAT2& planePoint, ImVec2& out)
{
	if (IsSprite2DSpace(item)) return ColliderPointToScreen2D(viewport, planePoint, out);
	if (!camera) return false;
	return WorldToScreen2D(PlanePointToWorld2D(item.plane, item, planePoint.x, planePoint.y), *camera, viewport, out);
}

static bool ItemCenterToScreen2D(const ECS::sys_CollisionNode2D::Item& item, const Camera* camera, const ECS::sys_CollisionNode2D::DebugViewport& viewport, ImVec2& out)
{
	if (IsSprite2DSpace(item)) return ColliderPointToScreen2D(viewport, item.center, out);
	if (!camera) return false;
	return WorldToScreen2D(item.center3D, *camera, viewport, out);
}

bool ECS::sys_CollisionNode2D::HitTestScreen(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse)
{
	if (!IsSprite2DSpace(item) && !camera) return false;

	if (item.type == CollisionNode2DShapeType::Rect)
	{
		const float x0 = item.center.x - item.halfSize.x;
		const float x1 = item.center.x + item.halfSize.x;
		const float y0 = item.center.y - item.halfSize.y;
		const float y1 = item.center.y + item.halfSize.y;
		ImVec2 p0{}, p1{}, p2{}, p3{};
		if (!ItemPointToScreen2D(item, camera, viewport, { x0, y0 }, p0)) return false;
		if (!ItemPointToScreen2D(item, camera, viewport, { x1, y0 }, p1)) return false;
		if (!ItemPointToScreen2D(item, camera, viewport, { x1, y1 }, p2)) return false;
		if (!ItemPointToScreen2D(item, camera, viewport, { x0, y1 }, p3)) return false;
		return PointInQuad2D(mouse, p0, p1, p2, p3);
	}

	ImVec2 c{};
	if (!ItemCenterToScreen2D(item, camera, viewport, c)) return false;
	float radiusPx = 4.0f;
	if (item.type == CollisionNode2DShapeType::Circle)
	{
		if (IsSprite2DSpace(item))
		{
			const DirectX::XMFLOAT2 scale = SpriteViewportScale2D(viewport);
			radiusPx = std::max(4.0f, item.radius * std::max(std::abs(scale.x), std::abs(scale.y)));
		}
		else
		{
			ImVec2 edge{};
			if (ItemPointToScreen2D(item, camera, viewport, { item.center.x + item.radius, item.center.y }, edge))
			{
				const float dx = edge.x - c.x;
				const float dy = edge.y - c.y;
				radiusPx = std::max(4.0f, std::sqrt(dx * dx + dy * dy));
			}
		}
	}
	const float dx = mouse.x - c.x;
	const float dy = mouse.y - c.y;
	return (dx * dx + dy * dy) <= radiusPx * radiusPx;
}


bool ECS::sys_CollisionNode2D::HitTestSettingListScreen(World& world, Entity e, const cmp_SettingList2D& srcList, const DebugViewport& viewport, const ImVec2& mouse, bool forceDropdownOpen)
{
	if (!viewport.valid || viewport.width <= 1.0f || viewport.height <= 1.0f) return false;

	const TransformComponent* tr = world.Get<TransformComponent>(e);
	if (!tr) return false;

	cmp_SettingList2D list = srcList;
	if (forceDropdownOpen)
	{
		list.runtimeDropdownOpen = true;
		if (list.runtimeDropdownVisibleItems <= 0)
		{
			list.runtimeDropdownVisibleItems = std::clamp(list.dropdownMaxVisibleItems, 1, std::max(1, static_cast<int>(list.items.size())));
		}
	}

	float left = 0.0f;
	float right = 0.0f;
	float top = 0.0f;
	float bottom = 0.0f;
	list.GetLocalInteractiveBounds(left, right, top, bottom);

	const DirectX::XMMATRIX w = static_cast<DirectX::XMMATRIX>(BuildFreshTransformWorldMatrix(world, e, *tr));
	auto localToWorld2 = [&](float x, float y) -> DirectX::XMFLOAT2
	{
		const DirectX::XMVECTOR p = DirectX::XMVectorSet(x, y, 0.0f, 1.0f);
		const DirectX::XMVECTOR wp = DirectX::XMVector3TransformCoord(p, w);
		DirectX::XMFLOAT3 out{};
		DirectX::XMStoreFloat3(&out, wp);
		return { out.x, out.y };
	};

	ImVec2 p0{}, p1{}, p2{}, p3{};
	if (!ColliderPointToScreen2D(viewport, localToWorld2(left,  top), p0)) return false;
	if (!ColliderPointToScreen2D(viewport, localToWorld2(right, top), p1)) return false;
	if (!ColliderPointToScreen2D(viewport, localToWorld2(right, bottom), p2)) return false;
	if (!ColliderPointToScreen2D(viewport, localToWorld2(left,  bottom), p3)) return false;
	return PointInQuad2D(mouse, p0, p1, p2, p3);
}

ECS::Entity ECS::sys_CollisionNode2D::ResolveSettingListPointerCaptureEntity(World& world, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse, bool insideViewport)
{
	(void)camera;
	if (!insideViewport) return {};

	Entity best{};
	int bestLayer = std::numeric_limits<int>::min();

	const bool pointerActive = ImGui::GetCurrentContext() &&
		(ImGui::IsMouseDown(ImGuiMouseButton_Left) ||
		 ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
		 ImGui::IsMouseReleased(ImGuiMouseButton_Left));

	world.View<cmp_SettingList2D>([&](Entity e, cmp_SettingList2D& list)
		{
			// リストの候補が他のCollisionNode2Dと重なる場合は、リスト側で入力を捕まえる。
			// Dropdown展開中と、候補選択/外側クリックで閉じた直後は、背面のStageView/Button等を反応させない。
			if (!list.IsRuntimeInteractable()) return;
			if (!list.IsDropdownMode()) return;
			if (list.items.empty()) return;

			const bool forceOpenArea = list.runtimeDropdownOpen ||
				list.runtimePointerBlockFrames > 0 ||
				list.runtimeClickedIndex >= 0 ||
				list.runtimeHoverIndex >= 0;
			const bool hitListArea = HitTestSettingListScreen(world, e, list, viewport, mouse, forceOpenArea);
			const bool captureOutsideClick = pointerActive && (list.runtimeDropdownOpen || list.runtimePointerBlockFrames > 0);
			if (!hitListArea && !captureOutsideClick) return;

			if (!best.IsValid() || list.layer > bestLayer || (list.layer == bestLayer && e.index > best.index))
			{
				best = e;
				bestLayer = list.layer;
			}
		});

	return best;
}

bool ECS::sys_CollisionNode2D::IsAllowedBySettingListPointerCapture(World& world, const Item& item, Entity captureEntity)
{
	if (!captureEntity.IsValid()) return true;
	if (item.entity != captureEntity) return false;

	const auto* list = world.Get<cmp_SettingList2D>(item.entity);
	if (!list) return false;

	// 同じEntityに別のCollision2D Cueが付いていても、リスト本体のCue以外は通さない。
	return item.cueName == list->collisionCueName;
}

bool ECS::sys_CollisionNode2D::IsMouseInsideViewport(const DebugViewport& viewport, const ImVec2& mouse)
{
	return viewport.valid && mouse.x >= viewport.x && mouse.x <= viewport.x + viewport.width && mouse.y >= viewport.y && mouse.y <= viewport.y + viewport.height;
}

ECS::sys_CollisionNode2D::DebugViewport ECS::sys_CollisionNode2D::ResolveDebugViewport()
{
	DebugViewport out{};
	const bool hasImGui = ImGui::GetCurrentContext() != nullptr;
	const bool editorUiVisible = hasImGui && EditorRuntimeState::IsEditorUiVisible();

	// ここは「当たり判定/ノード入力用の座標解決」でも使う。
	// そのため、GameScreenの座標はフレームをまたいで利用してよい。
	// ただし drawList だけはフレームをまたいで使えないため、現在フレームの時だけ入れる。
	if (editorUiVisible)
	{
		const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
		if (gameViewport.IsValid())
		{
			const auto& vp = gameViewport;
			out.drawList = EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport) ? vp.drawList : nullptr;
			out.x = vp.x;
			out.y = vp.y;
			out.width = vp.width;
			out.height = vp.height;
			out.clip = true;
			out.valid = (out.width > 1.0f && out.height > 1.0f);

			ImVec2 mouse{};
			const bool hasMouse = ResolveMousePositionForCollision2D(mouse);
			out.hovered = hasMouse && IsAppWindowForegroundForCollision2D() && (vp.hovered || IsMouseInsideViewport(out, mouse));
			return out;
		}
	}

	if (hasImGui)
	{
		ImGuiViewport* mainVp = ImGui::GetMainViewport();
		out.drawList = ImGui::GetForegroundDrawList(mainVp);
		out.x = mainVp ? mainVp->Pos.x : 0.0f;
		out.y = mainVp ? mainVp->Pos.y : 0.0f;
		out.width = mainVp ? mainVp->Size.x : ImGui::GetIO().DisplaySize.x;
		out.height = mainVp ? mainVp->Size.y : ImGui::GetIO().DisplaySize.y;
		out.valid = (out.width > 1.0f && out.height > 1.0f);

		ImVec2 mouse{};
		const bool hasMouse = ResolveMousePositionForCollision2D(mouse);
		out.hovered = hasMouse && IsAppWindowForegroundForCollision2D() && IsMouseInsideViewport(out, mouse);
		return out;
	}

#if defined(_WIN32)
	// ImGuiフレーム外のUpdateでも、ノードのPointerEnter/Hover/Exitは動かす。
	// ここでは描画先を作らず、座標だけ有効にする。
	if (HWND hWnd = Win32AppWindow::GetMainWindow())
	{
		RECT rc{};
		if (::GetClientRect(hWnd, &rc))
		{
			out.x = 0.0f;
			out.y = 0.0f;
			out.width = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
			out.height = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
			out.valid = (out.width > 1.0f && out.height > 1.0f);

			ImVec2 mouse{};
			const bool hasMouse = ResolveMousePositionForCollision2D(mouse);
			out.hovered = hasMouse && IsAppWindowForegroundForCollision2D() && IsMouseInsideViewport(out, mouse);
		}
	}
#endif
	return out;
}

void ECS::sys_CollisionNode2D::EmitNodeSignal(World& world, Entity entity, const cmp_CollisionNode2D& node, const cmp_CollisionNode2D::CollisionCue2D& cue, const char* suffix, const char* displaySuffix, const char* description)
{
	if (!suffix || !*suffix) return;

	std::string key = "Collision2D.";
	key += suffix;
	std::string display = "Collision2D ";
	display += (displaySuffix && *displaySuffix) ? displaySuffix : suffix;

	Debug::NodeGraph::EmitProgramSignal(world, entity, key, display, "Collision2D", description ? description : "CollisionNode2D event.", "cmp_CollisionNode2D", __FILE__, __LINE__);

	if (cue.emitNamedSignals && !cue.name.empty())
	{
		std::string namedKey = "Collision2D.";
		namedKey += cue.name;
		namedKey += ".";
		namedKey += suffix;
		std::string namedDisplay = cue.name;
		namedDisplay += " ";
		namedDisplay += (displaySuffix && *displaySuffix) ? displaySuffix : suffix;
		Debug::NodeGraph::EmitProgramSignal(world, entity, namedKey, namedDisplay, "Collision2D", description ? description : "CollisionNode2D named event.", "cmp_CollisionNode2D", __FILE__, __LINE__);
	}

	(void)node;
}

void ECS::sys_CollisionNode2D::EmitPointerSignals(World& world, const Item& item, bool hoverNow, bool insideViewport)
{
	if (!item.node || !item.cue || !item.node->enabled || !item.cue->enabled || !item.cue->active) return;
	cmp_CollisionNode2D& node = *item.node;
	cmp_CollisionNode2D::CollisionCue2D& cue = *item.cue;

	cue.runtimePointerHoverPrev = cue.runtimePointerHover;
	cue.runtimePointerHover = hoverNow;

	if (!cue.emitPointerSignals)
	{
		cue.runtimeStatus = hoverNow ? "Collision2D Cue Hover中" : "Collision2D Cue待機中";
		return;
	}

	if (!insideViewport)
	{
		if (cue.runtimePointerHoverPrev)
		{
			EmitNodeSignal(world, item.entity, node, cue, "PointerExit", "Pointer Exit", "マウスポインタがCollision2D Cue範囲から出た時に発火します。");
		}
		cue.runtimeStatus = "PointerはGame Viewport外です。";
		return;
	}

	if (hoverNow && !cue.runtimePointerHoverPrev)
	{
		EmitNodeSignal(world, item.entity, node, cue, "PointerEnter", "Pointer Enter", "マウスポインタがCollision2D Cue範囲に入った時に発火します。");
	}
	if (hoverNow)
	{
		// CollisionNode2Dは「ポインタがこの2D範囲に重なっているか」だけを通知する。
		// 右クリックなどの入力は sys_MouseCursor の Mouse.* ノードで独立して扱い、
		// クリック条件が必要な場合は Collision2D.RequireCueHover をGateとして挟む。
		EmitNodeSignal(world, item.entity, node, cue, "PointerHover", "Pointer Hover", "マウスポインタがCollision2D Cue範囲内にある間発火します。");
	}
	else if (cue.runtimePointerHoverPrev)
	{
		EmitNodeSignal(world, item.entity, node, cue, "PointerExit", "Pointer Exit", "マウスポインタがCollision2D Cue範囲から出た時に発火します。");
	}
}

void ECS::sys_CollisionNode2D::EmitOverlapSignals(World& world, const Item& item)
{
	if (!item.node || !item.cue || !item.node->enabled || !item.cue->enabled || !item.cue->active || !item.cue->emitOverlapSignals) return;
	cmp_CollisionNode2D& node = *item.node;
	cmp_CollisionNode2D::CollisionCue2D& cue = *item.cue;

	std::unordered_set<uint64_t> current;
	current.reserve(cue.runtimeOverlaps.size());
	for (Entity other : cue.runtimeOverlaps)
	{
		if (world.IsAlive(other)) current.insert(EntityKey(other));
	}

	auto& previous = m_previousOverlaps[CueKey(item.entity, item.cueName)];
	if (!current.empty())
	{
		EmitNodeSignal(world, item.entity, node, cue, "Hit", "Hit", "Collision2D Cueが対象のcmp_Collider2Dに重なっている間に発火します。");
	}
	for (uint64_t key : current)
	{
		if (previous.find(key) == previous.end())
		{
			EmitNodeSignal(world, item.entity, node, cue, "Enter", "Enter", "Collision2D Cueが対象のcmp_Collider2Dに入り始めた時に発火します。");
			break;
		}
	}
	for (uint64_t key : previous)
	{
		if (current.find(key) == current.end())
		{
			EmitNodeSignal(world, item.entity, node, cue, "Exit", "Exit", "Collision2D Cueが対象のcmp_Collider2Dから離れた時に発火します。");
			break;
		}
	}
	previous = std::move(current);
}

void ECS::sys_CollisionNode2D::Update(World& world, float /*dt*/)
{
	std::vector<Item> nodes;
	CollectNodeItems(world, nodes, true, false);

	if (SceneManager::Instance().ShouldBlockInputForWorld(&world))
	{
		for (const Item& item : nodes)
		{
			if (!item.cue) continue;
			item.cue->runtimePointerHoverPrev = item.cue->runtimePointerHover;
			item.cue->runtimePointerHover = false;
			item.cue->runtimeStatus = "Scene遷移中のためCollision2D Pointer入力を待機しています。";
		}
		return;
	}

	DebugViewport viewport = ResolveDebugViewport();
	ImVec2 mouse{};
	const bool hasMouse = ResolveMousePositionForCollision2D(mouse);
	const bool insideViewport = hasMouse && viewport.valid && viewport.hovered && IsMouseInsideViewport(viewport, mouse);
	const Camera* camera = Camera::GetActiveCamera();
	const Entity settingListCapture = ResolveSettingListPointerCaptureEntity(world, camera, viewport, mouse, insideViewport);

	for (const Item& item : nodes)
	{
		const bool scrollViewInputOK = sys_ScrollView2D::IsScreenPointAllowedForEntity(world, item.entity, mouse, viewport.x, viewport.y, viewport.width, viewport.height);
		const bool captureOK = IsAllowedBySettingListPointerCapture(world, item, settingListCapture);
		const bool hoverNow = insideViewport && scrollViewInputOK && captureOK && HitTestScreen(item, camera, viewport, mouse);
		EmitPointerSignals(world, item, hoverNow, insideViewport);
	}
}

void ECS::sys_CollisionNode2D::PostUpdate(World& world, float /*dt*/)
{
	std::vector<Item> nodes;
	std::vector<Item> colliders;
	CollectNodeItems(world, nodes, false, false);
	CollectColliderItems(world, colliders);

	std::unordered_set<uint64_t> aliveCueKeys;
	aliveCueKeys.reserve(nodes.size());

	const bool useSpatialHash = nodes.size() >= 16 && colliders.size() >= 16;
	const float cellSize = useSpatialHash ? ChooseCollisionNode2DCellSize(nodes, colliders) : 64.0f;
	std::unordered_map<uint64_t, std::vector<size_t>> colliderGrid;
	std::vector<size_t> largeColliders;
	std::vector<Aabb2> colliderAabbs;

	if (useSpatialHash)
	{
		colliderGrid.reserve(colliders.size() * 2);
		largeColliders.reserve(8);
		colliderAabbs.resize(colliders.size());

		for (size_t i = 0; i < colliders.size(); ++i)
		{
			colliderAabbs[i] = MakeCollisionNode2DBroadphaseAabb(colliders[i]);
			int minX = 0, maxX = 0, minY = 0, maxY = 0;
			if (!CollisionNode2DCellRange(colliderAabbs[i], cellSize, minX, maxX, minY, maxY))
			{
				largeColliders.push_back(i);
				continue;
			}

			for (int y = minY; y <= maxY; ++y)
			{
				for (int x = minX; x <= maxX; ++x)
				{
					colliderGrid[CollisionNode2DCellKey(colliders[i].plane, x, y)].push_back(i);
				}
			}
		}
	}

	// nodeごとに unordered_set を作ると、大量Cue時に確保コストが増える。
	// collider index の世代マークで候補重複を除去する。
	std::vector<size_t> candidates;
	candidates.reserve(64);
	std::vector<uint32_t> candidateMarks(useSpatialHash ? colliders.size() : 0u, 0u);
	uint32_t candidateMark = 1u;

	for (Item& nodeItem : nodes)
	{
		if (!nodeItem.node || !nodeItem.cue) continue;
		auto& cue = *nodeItem.cue;
		cue.runtimeOverlaps.clear();

		if (!useSpatialHash)
		{
			for (const Item& target : colliders)
			{
				if (nodeItem.entity == target.entity) continue;
				if (nodeItem.plane != target.plane) continue;
				if (!PassGroupMask(nodeItem, target)) continue;
				if (!TestOverlap(nodeItem, target)) continue;
				cue.runtimeOverlaps.push_back(target.entity);
			}
		}
		else
		{
			candidates.clear();
			if (++candidateMark == 0u)
			{
				std::fill(candidateMarks.begin(), candidateMarks.end(), 0u);
				candidateMark = 1u;
			}

			for (size_t index : largeColliders)
			{
				AddUniqueNode2DCandidate(candidates, candidateMarks, candidateMark, index);
			}

			const Aabb2 nodeAabb = MakeCollisionNode2DBroadphaseAabb(nodeItem);
			int minX = 0, maxX = 0, minY = 0, maxY = 0;
			if (CollisionNode2DCellRange(nodeAabb, cellSize, minX, maxX, minY, maxY))
			{
				for (int y = minY; y <= maxY; ++y)
				{
					for (int x = minX; x <= maxX; ++x)
					{
						const uint64_t key = CollisionNode2DCellKey(nodeItem.plane, x, y);
						auto it = colliderGrid.find(key);
						if (it == colliderGrid.end()) continue;
						for (size_t index : it->second)
						{
							AddUniqueNode2DCandidate(candidates, candidateMarks, candidateMark, index);
						}
					}
				}
			}
			else
			{
				for (size_t index = 0; index < colliders.size(); ++index)
				{
					AddUniqueNode2DCandidate(candidates, candidateMarks, candidateMark, index);
				}
			}

			for (size_t index : candidates)
			{
				if (index >= colliders.size()) continue;
				const Item& target = colliders[index];
				if (nodeItem.entity == target.entity) continue;
				if (nodeItem.plane != target.plane) continue;
				if (!PassGroupMask(nodeItem, target)) continue;
				if (!TestOverlap(nodeItem, target)) continue;
				cue.runtimeOverlaps.push_back(target.entity);
			}
		}

		cue.runtimeOverlapCount = static_cast<int>(cue.runtimeOverlaps.size());
		cue.runtimeOverlapping = cue.runtimeOverlapCount > 0;
		cue.runtimeStatus = cue.runtimeOverlapping
			? "Collision2D Cue接触中: " + std::to_string(cue.runtimeOverlapCount)
			: (cue.runtimePointerHover ? "Collision2D Cue Hover中" : "Collision2D Cue待機中");

		const uint64_t key = CueKey(nodeItem.entity, nodeItem.cueName);
		aliveCueKeys.insert(key);
		EmitOverlapSignals(world, nodeItem);
	}

	for (auto it = m_previousOverlaps.begin(); it != m_previousOverlaps.end();)
	{
		if (aliveCueKeys.find(it->first) == aliveCueKeys.end())
		{
			it = m_previousOverlaps.erase(it);
		}
		else
		{
			++it;
		}
	}
}
static void DrawNode2DShape(ImDrawList* drawList, const Camera* camera, const ECS::sys_CollisionNode2D::DebugViewport& viewport, const ECS::sys_CollisionNode2D::Item& item)
{
	if (!drawList || !item.node || !item.cue || !item.cue->debugDraw) return;
	const ImU32 color = item.cue->runtimePointerHover ? IM_COL32(255, 220, 60, 255) : IM_COL32(190, 110, 255, 255);
	const float thickness = item.cue->runtimePointerHover ? 3.0f : 2.0f;

	if (item.type == ECS::CollisionNode2DShapeType::Rect)
	{
		const float x0 = item.center.x - item.halfSize.x;
		const float x1 = item.center.x + item.halfSize.x;
		const float y0 = item.center.y - item.halfSize.y;
		const float y1 = item.center.y + item.halfSize.y;
		ImVec2 p0{}, p1{}, p2{}, p3{};
		if (!ItemPointToScreen2D(item, camera, viewport, { x0, y0 }, p0)) return;
		if (!ItemPointToScreen2D(item, camera, viewport, { x1, y0 }, p1)) return;
		if (!ItemPointToScreen2D(item, camera, viewport, { x1, y1 }, p2)) return;
		if (!ItemPointToScreen2D(item, camera, viewport, { x0, y1 }, p3)) return;
		drawList->AddLine(p0, p1, color, thickness);
		drawList->AddLine(p1, p2, color, thickness);
		drawList->AddLine(p2, p3, color, thickness);
		drawList->AddLine(p3, p0, color, thickness);
		return;
	}

	ImVec2 c{};
	if (!ItemCenterToScreen2D(item, camera, viewport, c)) return;
	float radiusPx = 5.0f;
	if (item.type == ECS::CollisionNode2DShapeType::Circle)
	{
		if (IsSprite2DSpace(item))
		{
			const DirectX::XMFLOAT2 scale = SpriteViewportScale2D(viewport);
			radiusPx = std::max(3.0f, item.radius * std::max(std::abs(scale.x), std::abs(scale.y)));
		}
		else
		{
			ImVec2 edge{};
			if (ItemPointToScreen2D(item, camera, viewport, { item.center.x + item.radius, item.center.y }, edge))
			{
				const float dx = edge.x - c.x;
				const float dy = edge.y - c.y;
				radiusPx = std::max(3.0f, std::sqrt(dx * dx + dy * dy));
			}
		}
	}
	drawList->AddCircle(c, radiusPx, color, 32, thickness);
}

void ECS::sys_CollisionNode2D::DrawDebugOverlay(World& world)
{
	if (!ImGui::GetCurrentContext()) return;
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;

	// Play中もdebug shapeを消さない。収集bufferを再利用し、一時allocationのframe spikeだけを除く。
	static thread_local std::vector<Item> nodes;
	CollectNodeItems(world, nodes, false, true);
	DebugViewport viewport = ResolveDebugViewport();
	if (!IsValidDebugViewportRect(viewport)) return;

	// ResolveDebugViewport() はノード入力判定にも使うため、drawListがnullptrでもvalidにする。
	// 実際に描画するこの場所だけ、現在フレームのForegroundDrawListを補う。
	if (!viewport.drawList)
	{
		viewport.drawList = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
	}
	if (!IsValidDebugViewportForDraw(viewport)) return;

	const Camera* camera = Camera::GetActiveCamera();
	const bool useClip = viewport.clip &&
		std::isfinite(viewport.x + viewport.width) &&
		std::isfinite(viewport.y + viewport.height);
	if (useClip)
	{
		viewport.drawList->PushClipRect(ImVec2(viewport.x, viewport.y), ImVec2(viewport.x + viewport.width, viewport.y + viewport.height), true);
	}
	for (const Item& item : nodes)
	{
		if (!item.node || !item.cue || !item.cue->debugDraw) continue;
		if (!item.node->enabled || !item.cue->enabled || !item.cue->active) continue;
		DrawNode2DShape(viewport.drawList, camera, viewport, item);
	}
	if (useClip)
	{
		viewport.drawList->PopClipRect();
	}
}

void ECS::sys_CollisionNode2D::ExportToEditor(World& world)
{
	DrawDebugOverlay(world);
}

namespace HRGen_sys_CollisionNode2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_CollisionNode2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_CollisionNode2D>();
	}

	static void Cmd_Rebuild(HotReload::HostContext& host, HotReload::SceneContext& scene)
	{
		if (host.RebuildScenePipelines) host.RebuildScenePipelines(scene);
		if (host.Log)
		{
			const std::string message = HotReload::MakeCommandLabel(kTypeKey, ": rebuild requested");
			host.Log(message.c_str());
		}
	}
}

void Register_sys_CollisionNode2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_CollisionNode2D, 240, &HRGen_sys_CollisionNode2D::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_CollisionNode2D, &HRGen_sys_CollisionNode2D::Cmd_Rebuild);

	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;
	auto& signalRegistry = Debug::NodeGraph::NodeGraphSignalRegistry::Instance();
	signalRegistry.RegisterRaw("Collision2D.PointerEnter", "Collision2D Pointer Enter", "Collision2D", "マウスポインタがCollision2D Cue範囲に入った時に発火します。右クリックなどの入力は Mouse イベントと分けて使います。", "cmp_CollisionNode2D", 10, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("Collision2D.PointerHover", "Collision2D Pointer Hover", "Collision2D", "マウスポインタがCollision2D Cue範囲内にある間発火します。", "cmp_CollisionNode2D", 11, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("Collision2D.PointerExit", "Collision2D Pointer Exit", "Collision2D", "マウスポインタがCollision2D Cue範囲から出た時に発火します。", "cmp_CollisionNode2D", 12, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("Collision2D.Hit", "Collision2D Hit", "Collision2D", "Collision2D Cueが対象のcmp_Collider2Dに重なっている間に発火します。", "cmp_CollisionNode2D", 40, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("Collision2D.Enter", "Collision2D Enter", "Collision2D", "Collision2D Cueが対象のcmp_Collider2Dに入り始めた時に発火します。", "cmp_CollisionNode2D", 41, ownerId, __FILE__, __LINE__);
	signalRegistry.RegisterRaw("Collision2D.Exit", "Collision2D Exit", "Collision2D", "Collision2D Cueが対象のcmp_Collider2Dから離れた時に発火します。", "cmp_CollisionNode2D", 42, ownerId, __FILE__, __LINE__);

	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_CollisionNode2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_CollisionNode2D::kTypeKey);
		host.Log(message.c_str());
	}
}
