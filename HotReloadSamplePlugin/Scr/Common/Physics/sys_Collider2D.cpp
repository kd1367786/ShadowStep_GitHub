#include "Pch.h"
#include "Scr/Common/Physics/sys_Collider2D.h"

#include "Framework/Runtime/EditorBridge.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"

// System実装。ヘッダー側は宣言と型定義のみを保持する。
namespace ECS
{

// -----------------------------------------------------------------------------
// Systemフェーズ / 重複判定API
// -----------------------------------------------------------------------------
SystemPhaseMask sys_Collider2D::GetPhaseMask() const
{
	return PhaseBit(SystemPhase::PostUpdate) | PhaseBit(SystemPhase::ExportToEditor);
}

void sys_Collider2D::PostUpdate(World& world, float /*dt*/)
{
	std::vector<Item> items;
	CollectItems(world, items, true, false);

	if (items.size() < 32)
	{
		// 少数なら総当たりの方が管理コストが小さい。
		for (size_t i = 0; i < items.size(); ++i)
		{
			for (size_t j = i + 1; j < items.size(); ++j)
			{
				TryAppendOverlapPair(items[i], items[j]);
			}
		}
	}
	else
	{
		ResolveOverlapsWithSpatialHash(items);
	}

	for (Item& item : items)
	{
		cmp_Collider2D& col = *item.component;
		col.overlapCount = static_cast<int>(col.runtimeOverlaps.size());
		col.isTouchingNow = col.overlapCount > 0;
		col.runtimeStatus = col.isTouchingNow
			? "Collider2D接触中: " + std::to_string(col.overlapCount)
			: "Collider2D接触なし";
	}
}

void sys_Collider2D::ExportToEditor(World& world)
{
	DrawDebugOverlay(world);
}

bool sys_Collider2D::HasAnyOverlappingEntity(World& world, Entity e, uint32_t typeMask) const
{
	return CountOverlappingEntitiesFast(world, e, typeMask) > 0;
}

int sys_Collider2D::CountOverlappingEntitiesFast(World& world, Entity e, uint32_t typeMask) const
{
	const cmp_Collider2D* col = world.Get<cmp_Collider2D>(e);
	if (!col) return 0;

	int count = 0;
	for (Entity other : col->runtimeOverlaps)
	{
		const cmp_Collider2D* otherCol = world.Get<cmp_Collider2D>(other);
		if (!otherCol || !otherCol->enabled) continue;
		if ((otherCol->typeMask & typeMask) == 0u) continue;
		++count;
	}
	return count;
}

std::vector<Entity> sys_Collider2D::GetOverlappingEntities(World& world, Entity e, uint32_t typeMask) const
{
	std::vector<Entity> out;
	const cmp_Collider2D* col = world.Get<cmp_Collider2D>(e);
	if (!col) return out;

	out.reserve(col->runtimeOverlaps.size());
	for (Entity other : col->runtimeOverlaps)
	{
		const cmp_Collider2D* otherCol = world.Get<cmp_Collider2D>(other);
		if (!otherCol || !otherCol->enabled) continue;
		if ((otherCol->typeMask & typeMask) == 0u) continue;
		out.push_back(other);
	}
	return out;
}

Math::Matrix sys_Collider2D::BuildFreshTransformWorldMatrix(World& world, Entity e, const TransformComponent& tr, int depth)
{
	(void)e;
	if (depth > 64)
	{
		return tr.world;
	}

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

Math::Matrix sys_Collider2D::ResolveColliderWorldMatrix(World& world, Entity e, const TransformComponent& tr)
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

// -----------------------------------------------------------------------------
// Componentからの判定データ収集
// -----------------------------------------------------------------------------
void sys_Collider2D::CollectItems(World& world, std::vector<Item>& items, bool clearRuntime, bool includeDisabled)
{
	items.clear();
	items.reserve(128);

	world.View<cmp_Collider2D>(
		[&](Entity e, cmp_Collider2D& col)
		{
			if (clearRuntime)
			{
				col.runtimeOverlaps.clear();
				col.isTouchingNow = false;
				col.overlapCount = 0;
			}

			if (!col.enabled)
			{
				if (clearRuntime)
				{
					col.runtimeStatus = "Collider2Dが無効です。";
				}
				if (!includeDisabled) return;
			}

			const TransformComponent* tr = world.Get<TransformComponent>(e);
			if (!tr)
			{
				if (clearRuntime)
				{
					col.runtimeStatus = "TransformComponentが無いため、Collider2Dを更新できません。";
				}
				return;
			}

			const Math::Matrix colliderWorld = ResolveColliderWorldMatrix(world, e, *tr);

			Item item{};
			item.entity = e;
			item.component = &col;
			item.plane = col.plane;
			item.type = col.shape.type;
			item.center3D = TransformLocalOffset(colliderWorld, col.plane, col.shape.localOffset);
			item.center = ProjectPoint(col.plane, item.center3D);

			const DirectX::XMFLOAT2 scale = ExtractPlaneScale(colliderWorld, col.plane);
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

float sys_Collider2D::Clamp(float v, float lo, float hi)
{
	return (v < lo) ? lo : ((v > hi) ? hi : v);
}

float sys_Collider2D::LengthSq(const DirectX::XMFLOAT2& v)
{
	return v.x * v.x + v.y * v.y;
}

DirectX::XMFLOAT2 sys_Collider2D::Sub(const DirectX::XMFLOAT2& a, const DirectX::XMFLOAT2& b)
{
	return { a.x - b.x, a.y - b.y };
}

DirectX::XMFLOAT2 sys_Collider2D::ClampPointToAabb(const DirectX::XMFLOAT2& p, const Aabb2& a)
{
	return { Clamp(p.x, a.min.x, a.max.x), Clamp(p.y, a.min.y, a.max.y) };
}

sys_Collider2D::Aabb2 sys_Collider2D::MakeAabb(const Item& item)
{
	return {
		{ item.center.x - item.halfSize.x, item.center.y - item.halfSize.y },
		{ item.center.x + item.halfSize.x, item.center.y + item.halfSize.y }
	};
}

bool sys_Collider2D::TestAabbAabb(const Aabb2& a, const Aabb2& b)
{
	return (a.min.x <= b.max.x && a.max.x >= b.min.x) &&
		   (a.min.y <= b.max.y && a.max.y >= b.min.y);
}

bool sys_Collider2D::TestPointAabb(const DirectX::XMFLOAT2& p, const Aabb2& a)
{
	return p.x >= a.min.x && p.x <= a.max.x && p.y >= a.min.y && p.y <= a.max.y;
}

bool sys_Collider2D::TestCircleCircle(const DirectX::XMFLOAT2& ca, float ra, const DirectX::XMFLOAT2& cb, float rb)
{
	const DirectX::XMFLOAT2 d = Sub(ca, cb);
	const float r = ra + rb;
	return LengthSq(d) <= r * r;
}

bool sys_Collider2D::TestCircleAabb(const DirectX::XMFLOAT2& c, float r, const Aabb2& a)
{
	const DirectX::XMFLOAT2 closest = ClampPointToAabb(c, a);
	const DirectX::XMFLOAT2 d = Sub(c, closest);
	return LengthSq(d) <= r * r;
}

bool sys_Collider2D::TestPointCircle(const DirectX::XMFLOAT2& p, const DirectX::XMFLOAT2& c, float r)
{
	const DirectX::XMFLOAT2 d = Sub(p, c);
	return LengthSq(d) <= r * r;
}

// -----------------------------------------------------------------------------
// 基本形状の判定処理
// -----------------------------------------------------------------------------
bool sys_Collider2D::TestOverlap(const Item& a, const Item& b)
{
	if (a.type == Collider2DShapeType::Point && b.type == Collider2DShapeType::Point)
	{
		const DirectX::XMFLOAT2 d = Sub(a.center, b.center);
		return LengthSq(d) <= 0.000001f;
	}

	if (a.type == Collider2DShapeType::Point)
	{
		if (b.type == Collider2DShapeType::Circle) return TestPointCircle(a.center, b.center, b.radius);
		return TestPointAabb(a.center, MakeAabb(b));
	}
	if (b.type == Collider2DShapeType::Point)
	{
		if (a.type == Collider2DShapeType::Circle) return TestPointCircle(b.center, a.center, a.radius);
		return TestPointAabb(b.center, MakeAabb(a));
	}

	if (a.type == Collider2DShapeType::Circle && b.type == Collider2DShapeType::Circle)
	{
		return TestCircleCircle(a.center, a.radius, b.center, b.radius);
	}
	if (a.type == Collider2DShapeType::Circle && b.type == Collider2DShapeType::Rect)
	{
		return TestCircleAabb(a.center, a.radius, MakeAabb(b));
	}
	if (a.type == Collider2DShapeType::Rect && b.type == Collider2DShapeType::Circle)
	{
		return TestCircleAabb(b.center, b.radius, MakeAabb(a));
	}

	return TestAabbAabb(MakeAabb(a), MakeAabb(b));
}

bool sys_Collider2D::PassGroupMask(const Item& a, const Item& b)
{
	const uint16_t ag = static_cast<uint16_t>(a.group);
	const uint16_t bg = static_cast<uint16_t>(b.group);
	const uint16_t am = static_cast<uint16_t>(a.mask);
	const uint16_t bm = static_cast<uint16_t>(b.mask);
	return ((ag & bm) != 0u) && ((bg & am) != 0u);
}

bool sys_Collider2D::TryAppendOverlapPair(Item& a, Item& b)
{
	if (a.plane != b.plane) return false;
	if (!PassGroupMask(a, b)) return false;
	if (!TestOverlap(a, b)) return false;

	if (a.component) a.component->runtimeOverlaps.push_back(b.entity);
	if (b.component) b.component->runtimeOverlaps.push_back(a.entity);
	return true;
}

sys_Collider2D::Aabb2 sys_Collider2D::MakeBroadphaseAabb(const Item& item)
{
	float hx = item.halfSize.x;
	float hy = item.halfSize.y;
	if (item.type == Collider2DShapeType::Circle)
	{
		hx = item.radius;
		hy = item.radius;
	}
	else if (item.type == Collider2DShapeType::Point)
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

float sys_Collider2D::ChooseBroadphaseCellSize(const std::vector<Item>& items)
{
	if (items.empty()) return 64.0f;

	float sumDiameter = 0.0f;
	int count = 0;
	for (const Item& item : items)
	{
		if (!std::isfinite(item.center.x) || !std::isfinite(item.center.y)) continue;
		const Aabb2 a = MakeBroadphaseAabb(item);
		const float dx = std::max(0.001f, a.max.x - a.min.x);
		const float dy = std::max(0.001f, a.max.y - a.min.y);
		sumDiameter += std::max(dx, dy);
		++count;
	}

	if (count <= 0) return 64.0f;
	const float averageDiameter = sumDiameter / static_cast<float>(count);
	return std::clamp(averageDiameter * 2.0f, 1.0f, 512.0f);
}

int sys_Collider2D::BroadphaseCellCoord(float v, float cellSize)
{
	if (!std::isfinite(v) || !std::isfinite(cellSize) || cellSize <= 0.0f) return 0;
	return static_cast<int>(std::floor(v / cellSize));
}

uint64_t sys_Collider2D::BroadphaseCellKey(Collider2DPlane plane, int x, int y)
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

bool sys_Collider2D::IsLargeBroadphaseItem(const Aabb2& aabb, float cellSize, int* outMinX, int* outMaxX, int* outMinY, int* outMaxY)
{
	const int minX = BroadphaseCellCoord(aabb.min.x, cellSize);
	const int maxX = BroadphaseCellCoord(aabb.max.x, cellSize);
	const int minY = BroadphaseCellCoord(aabb.min.y, cellSize);
	const int maxY = BroadphaseCellCoord(aabb.max.y, cellSize);
	if (outMinX) *outMinX = minX;
	if (outMaxX) *outMaxX = maxX;
	if (outMinY) *outMinY = minY;
	if (outMaxY) *outMaxY = maxY;

	const int64_t sx = static_cast<int64_t>(maxX) - static_cast<int64_t>(minX) + 1;
	const int64_t sy = static_cast<int64_t>(maxY) - static_cast<int64_t>(minY) + 1;
	return sx <= 0 || sy <= 0 || (sx * sy) > 128;
}

void sys_Collider2D::AddUniqueCandidate(std::vector<size_t>& candidates, std::vector<uint32_t>& candidateMarks, uint32_t mark, size_t index)
{
	if (index >= candidateMarks.size()) return;
	if (candidateMarks[index] == mark) return;
	candidateMarks[index] = mark;
	candidates.push_back(index);
}

// -----------------------------------------------------------------------------
// 空間ハッシュによるBroadphase
// -----------------------------------------------------------------------------
void sys_Collider2D::ResolveOverlapsWithSpatialHash(std::vector<Item>& items)
{
	const float cellSize = ChooseBroadphaseCellSize(items);
	std::unordered_map<uint64_t, std::vector<size_t>> grid;
	grid.reserve(items.size() * 2);

	std::vector<Aabb2> aabbs(items.size());
	for (size_t i = 0; i < items.size(); ++i)
	{
		aabbs[i] = MakeBroadphaseAabb(items[i]);
	}

	std::vector<size_t> largeItems;
	largeItems.reserve(8);

	// 各Itemごとに unordered_set を作ると、判定数が増えた時に確保コストが目立つ。
	// index単位の世代マークで候補重複だけを避ける。
	std::vector<size_t> candidates;
	candidates.reserve(64);
	std::vector<uint32_t> candidateMarks(items.size(), 0u);
	uint32_t candidateMark = 1u;

	for (size_t i = 0; i < items.size(); ++i)
	{
		int minX = 0, maxX = 0, minY = 0, maxY = 0;
		const bool large = IsLargeBroadphaseItem(aabbs[i], cellSize, &minX, &maxX, &minY, &maxY);

		candidates.clear();
		if (++candidateMark == 0u)
		{
			std::fill(candidateMarks.begin(), candidateMarks.end(), 0u);
			candidateMark = 1u;
		}

		if (large)
		{
			for (size_t j = 0; j < i; ++j)
			{
				AddUniqueCandidate(candidates, candidateMarks, candidateMark, j);
			}
		}
		else
		{
			for (size_t j : largeItems)
			{
				AddUniqueCandidate(candidates, candidateMarks, candidateMark, j);
			}

			for (int y = minY; y <= maxY; ++y)
			{
				for (int x = minX; x <= maxX; ++x)
				{
					const uint64_t key = BroadphaseCellKey(items[i].plane, x, y);
					auto it = grid.find(key);
					if (it == grid.end()) continue;
					for (size_t j : it->second)
					{
						AddUniqueCandidate(candidates, candidateMarks, candidateMark, j);
					}
				}
			}
		}

		for (size_t j : candidates)
		{
			if (j >= i) continue;
			TryAppendOverlapPair(items[j], items[i]);
		}

		if (large)
		{
			largeItems.push_back(i);
		}
		else
		{
			for (int y = minY; y <= maxY; ++y)
			{
				for (int x = minX; x <= maxX; ++x)
				{
					grid[BroadphaseCellKey(items[i].plane, x, y)].push_back(i);
				}
			}
		}
	}
}

DirectX::XMFLOAT3 sys_Collider2D::OffsetTo3D(Collider2DPlane plane, const DirectX::XMFLOAT2& offset)
{
	if (plane == Collider2DPlane::XZ)
	{
		return { offset.x, 0.0f, offset.y };
	}
	return { offset.x, offset.y, 0.0f };
}

DirectX::XMFLOAT3 sys_Collider2D::TransformLocalOffset(const Math::Matrix& world, Collider2DPlane plane, const DirectX::XMFLOAT2& offset)
{
	const DirectX::XMFLOAT3 o = OffsetTo3D(plane, offset);
	const DirectX::XMVECTOR v = DirectX::XMLoadFloat3(&o);
	const DirectX::XMMATRIX m = static_cast<DirectX::XMMATRIX>(world);
	DirectX::XMFLOAT3 out{};
	DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformCoord(v, m));
	return out;
}

DirectX::XMFLOAT2 sys_Collider2D::ProjectPoint(Collider2DPlane plane, const DirectX::XMFLOAT3& p)
{
	if (plane == Collider2DPlane::XZ)
	{
		return { p.x, p.z };
	}
	return { p.x, p.y };
}

DirectX::XMFLOAT3 sys_Collider2D::PlanePointToWorld(Collider2DPlane plane, const Item& item, float x, float y)
{
	if (plane == Collider2DPlane::XZ)
	{
		return { x, item.center3D.y, y };
	}
	return { x, y, item.center3D.z };
}

float sys_Collider2D::AxisLength(float x, float y, float z)
{
	return std::sqrt(x * x + y * y + z * z);
}

DirectX::XMFLOAT2 sys_Collider2D::ExtractPlaneScale(const Math::Matrix& m, Collider2DPlane plane)
{
	const float sx = AxisLength(m._11, m._12, m._13);
	const float sy = AxisLength(m._21, m._22, m._23);
	const float sz = AxisLength(m._31, m._32, m._33);
	if (plane == Collider2DPlane::XZ)
	{
		return { sx, sz };
	}
	return { sx, sy };
}

// -----------------------------------------------------------------------------
// Editor表示の座標変換
// -----------------------------------------------------------------------------
bool sys_Collider2D::WorldToScreen(const DirectX::XMFLOAT3& worldPos, const Camera& camera, const DebugViewport& viewport, ImVec2& out)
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

bool sys_Collider2D::IsSprite2DSpace(const Item& item)
{
	return item.plane == Collider2DPlane::XY;
}

DirectX::XMFLOAT2 sys_Collider2D::Sprite2DViewportScale(const DebugViewport& viewport)
{
	// SpriteShader は Dx12Device のレンダーターゲットサイズを基準に、
	// 「画面中心原点・1単位=1レンダーターゲットpx」の直交座標で描画する。
	// Game ウィンドウはそのレンダーターゲットを ImGui 上で縮小/拡大表示するため、
	// Collider2D のデバッグ表示/クリック判定も同じ表示倍率を掛けないと、
	// Transform を動かした時に Sprite と Collider の移動量がずれる。
	const float rtW = Sprite2DCanvas::Width();
	const float rtH = Sprite2DCanvas::Height();
	const float sx = (rtW > 1.0f) ? (viewport.width / rtW) : 1.0f;
	const float sy = (rtH > 1.0f) ? (viewport.height / rtH) : sx;
	return { sx, sy };
}

bool sys_Collider2D::ColliderPointToScreen2D(const DebugViewport& viewport, const DirectX::XMFLOAT2& p, ImVec2& out)
{
	if (!viewport.valid) return false;
	const DirectX::XMFLOAT2 scale = Sprite2DViewportScale(viewport);
	out.x = viewport.x + viewport.width * 0.5f + p.x * scale.x;
	out.y = viewport.y + viewport.height * 0.5f - p.y * scale.y;
	return std::isfinite(out.x) && std::isfinite(out.y);
}

bool sys_Collider2D::ItemPointToScreen(const Item& item, const Camera* camera, const DebugViewport& viewport,
			const DirectX::XMFLOAT2& planePoint, ImVec2& out)
{
	if (IsSprite2DSpace(item))
	{
		return ColliderPointToScreen2D(viewport, planePoint, out);
	}

	if (!camera) return false;
	return WorldToScreen(PlanePointToWorld(item.plane, item, planePoint.x, planePoint.y), *camera, viewport, out);
}

bool sys_Collider2D::ItemCenterToScreen(const Item& item, const Camera* camera, const DebugViewport& viewport, ImVec2& out)
{
	if (IsSprite2DSpace(item))
	{
		return ColliderPointToScreen2D(viewport, item.center, out);
	}

	if (!camera) return false;
	return WorldToScreen(item.center3D, *camera, viewport, out);
}

bool sys_Collider2D::IsValidViewportRect(const DebugViewport& viewport)
{
	return viewport.valid &&
		std::isfinite(viewport.x) &&
		std::isfinite(viewport.y) &&
		std::isfinite(viewport.width) &&
		std::isfinite(viewport.height) &&
		viewport.width > 1.0f &&
		viewport.height > 1.0f;
}

bool sys_Collider2D::IsValidViewportDrawTarget(const DebugViewport& viewport)
{
	return IsValidViewportRect(viewport) && viewport.drawList != nullptr;
}

sys_Collider2D::DebugViewport sys_Collider2D::ResolveMainDebugViewport()
{
	DebugViewport out{};
	ImGuiViewport* mainVp = ImGui::GetMainViewport();
	out.drawList = ImGui::GetForegroundDrawList(mainVp);
	out.x = mainVp ? mainVp->Pos.x : 0.0f;
	out.y = mainVp ? mainVp->Pos.y : 0.0f;
	out.width = mainVp ? mainVp->Size.x : ImGui::GetIO().DisplaySize.x;
	out.height = mainVp ? mainVp->Size.y : ImGui::GetIO().DisplaySize.y;
	out.clip = false;
	out.valid = (out.width > 1.0f && out.height > 1.0f);

	const ImVec2 mouse = ImGui::GetIO().MousePos;
	out.hovered = mouse.x >= out.x && mouse.x <= out.x + out.width &&
		mouse.y >= out.y && mouse.y <= out.y + out.height;
	return out;
}

sys_Collider2D::DebugViewport sys_Collider2D::ResolveDebugViewport()
{
	DebugViewport out{};

	// GameウィンドウのdrawListは、GameScreen::DrawUI()がこのImGuiフレームで
	// 呼ばれている時だけ安全に使える。
	// 当たり判定用の座標と違い、ImDrawList* はフレームをまたげない。
	if (s_debugUseGameViewport && EditorRuntimeState::IsEditorUiVisible())
	{
		const EditorRuntimeState::GameViewport gameViewport = EditorRuntimeState::GetGameViewport();
		if (gameViewport.IsValid() && EditorRuntimeState::HasCurrentFrameDrawTarget(gameViewport))
		{
			const auto& vp = gameViewport;
			out.drawList = vp.drawList;
			out.x = vp.x;
			out.y = vp.y;
			out.width = vp.width;
			out.height = vp.height;
			out.clip = s_debugClipToViewport;
			out.hovered = vp.hovered;
			out.valid = (out.width > 1.0f && out.height > 1.0f);
			if (IsValidViewportDrawTarget(out)) return out;
		}
	}

	// Play中 / F1非表示 / Editor Heavy Windows OFF / GameScreen未描画フレームでは、
	// 古いGameScreenのdrawListを使わず、必ず現在フレームのForegroundDrawListへ逃がす。
	return ResolveMainDebugViewport();
}

bool sys_Collider2D::IsSelected(Entity e)
{
	return EditorBridge::Selection::HasEcs() && EditorBridge::Selection::GetEcs() == e;
}

ImU32 sys_Collider2D::DebugColor(const Item& item, bool selected)
{
	if (selected) return IM_COL32(255, 255, 255, 255);
	if (!item.component || !item.component->enabled) return IM_COL32(130, 130, 130, 170);
	if (item.component->isTouchingNow) return IM_COL32(255, 100, 70, 255);

	switch (item.type)
	{
	case Collider2DShapeType::Point:  return IM_COL32(255, 220, 70, 255);
	case Collider2DShapeType::Circle: return IM_COL32(80, 220, 140, 255);
	case Collider2DShapeType::Rect:   return IM_COL32(80, 190, 255, 255);
	default: return IM_COL32(200, 200, 200, 255);
	}
}

void sys_Collider2D::DrawDebugRect(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport,
			const Item& item, ImU32 color, float thickness)
{
	const float x0 = item.center.x - item.halfSize.x;
	const float x1 = item.center.x + item.halfSize.x;
	const float y0 = item.center.y - item.halfSize.y;
	const float y1 = item.center.y + item.halfSize.y;

	ImVec2 p0{}, p1{}, p2{}, p3{};
	if (!ItemPointToScreen(item, camera, viewport, { x0, y0 }, p0)) return;
	if (!ItemPointToScreen(item, camera, viewport, { x1, y0 }, p1)) return;
	if (!ItemPointToScreen(item, camera, viewport, { x1, y1 }, p2)) return;
	if (!ItemPointToScreen(item, camera, viewport, { x0, y1 }, p3)) return;

	drawList->AddLine(p0, p1, color, thickness);
	drawList->AddLine(p1, p2, color, thickness);
	drawList->AddLine(p2, p3, color, thickness);
	drawList->AddLine(p3, p0, color, thickness);
}

void sys_Collider2D::DrawDebugCircle(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport,
			const Item& item, ImU32 color, float thickness)
{
	ImVec2 center{};
	if (!ItemCenterToScreen(item, camera, viewport, center)) return;

	float radiusPx = std::max(1.0f, item.radius);
	if (IsSprite2DSpace(item))
	{
		const DirectX::XMFLOAT2 scale = Sprite2DViewportScale(viewport);
		radiusPx = std::max(1.0f, item.radius * std::max(std::abs(scale.x), std::abs(scale.y)));
	}
	else
	{
		ImVec2 edge{};
		const DirectX::XMFLOAT2 px{ item.center.x + item.radius, item.center.y };
		if (ItemPointToScreen(item, camera, viewport, px, edge))
		{
			const float dx = edge.x - center.x;
			const float dy = edge.y - center.y;
			radiusPx = std::max(1.0f, std::sqrt(dx * dx + dy * dy));
		}
	}

	drawList->AddCircle(center, radiusPx, color, std::clamp(s_debugCircleSegments, 12, 128), thickness);
}

void sys_Collider2D::DrawDebugPoint(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport,
			const Item& item, ImU32 color, float thickness)
{
	ImVec2 c{};
	if (!ItemCenterToScreen(item, camera, viewport, c)) return;

	const float r = std::max(2.0f, s_debugPointSizePx);
	drawList->AddCircle(c, r, color, 12, thickness);
	drawList->AddLine(ImVec2(c.x - r, c.y), ImVec2(c.x + r, c.y), color, thickness);
	drawList->AddLine(ImVec2(c.x, c.y - r), ImVec2(c.x, c.y + r), color, thickness);
}

void sys_Collider2D::DrawDebugLabel(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport, const Item& item, ImU32 color)
{
	if (!s_debugDrawLabels) return;

	ImVec2 c{};
	if (!ItemCenterToScreen(item, camera, viewport, c)) return;

	char label[128]{};
	std::snprintf(label, sizeof(label), "ECS(%u,%u) %s %s%s",
		item.entity.index,
		item.entity.generation,
		cmp_Collider2D::ShapeName(item.type),
		cmp_Collider2D::PlaneName(item.plane),
		(item.component && item.component->isTouchingNow) ? " HIT" : "");

	drawList->AddText(ImVec2(c.x + 6.0f, c.y + 6.0f), color, label);
}

void sys_Collider2D::DrawOneDebugShape(ImDrawList* drawList, const Camera* camera, const DebugViewport& viewport, const Item& item)
{
	if (!item.component) return;
	if (!item.component->debugDraw) return;
	if (!item.component->enabled && !s_debugDrawDisabled) return;

	const bool selected = IsSelected(item.entity);
	if (s_debugOnlySelected && !selected) return;

	// XZ は3D空間用なのでカメラが無い時は描かない。
	// XY はSprite2Dと同じ画面2D空間なのでカメラ無しでも描ける。
	if (!IsSprite2DSpace(item) && !camera) return;

	const ImU32 color = DebugColor(item, selected);
	const float thickness = std::max(1.0f, s_debugLineThickness + (selected ? 1.0f : 0.0f));

	switch (item.type)
	{
	case Collider2DShapeType::Point:
		DrawDebugPoint(drawList, camera, viewport, item, color, thickness);
		break;
	case Collider2DShapeType::Circle:
		DrawDebugCircle(drawList, camera, viewport, item, color, thickness);
		break;
	case Collider2DShapeType::Rect:
	default:
		DrawDebugRect(drawList, camera, viewport, item, color, thickness);
		break;
	}

	DrawDebugLabel(drawList, camera, viewport, item, color);
}

bool sys_Collider2D::PointInTriangle(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c)
{
	const float d1 = (p.x - b.x) * (a.y - b.y) - (a.x - b.x) * (p.y - b.y);
	const float d2 = (p.x - c.x) * (b.y - c.y) - (b.x - c.x) * (p.y - c.y);
	const float d3 = (p.x - a.x) * (c.y - a.y) - (c.x - a.x) * (p.y - a.y);
	const bool hasNeg = (d1 < 0.0f) || (d2 < 0.0f) || (d3 < 0.0f);
	const bool hasPos = (d1 > 0.0f) || (d2 > 0.0f) || (d3 > 0.0f);
	return !(hasNeg && hasPos);
}

bool sys_Collider2D::PointInQuad(const ImVec2& p, const ImVec2& a, const ImVec2& b, const ImVec2& c, const ImVec2& d)
{
	return PointInTriangle(p, a, b, c) || PointInTriangle(p, a, c, d);
}

bool sys_Collider2D::HitTestScreenRect(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse)
{
	const float x0 = item.center.x - item.halfSize.x;
	const float x1 = item.center.x + item.halfSize.x;
	const float y0 = item.center.y - item.halfSize.y;
	const float y1 = item.center.y + item.halfSize.y;

	ImVec2 p0{}, p1{}, p2{}, p3{};
	if (!ItemPointToScreen(item, camera, viewport, { x0, y0 }, p0)) return false;
	if (!ItemPointToScreen(item, camera, viewport, { x1, y0 }, p1)) return false;
	if (!ItemPointToScreen(item, camera, viewport, { x1, y1 }, p2)) return false;
	if (!ItemPointToScreen(item, camera, viewport, { x0, y1 }, p3)) return false;
	return PointInQuad(mouse, p0, p1, p2, p3);
}

bool sys_Collider2D::HitTestScreenCircle(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse)
{
	ImVec2 c{};
	if (!ItemCenterToScreen(item, camera, viewport, c)) return false;

	float radiusPx = std::max(4.0f, item.radius);
	if (IsSprite2DSpace(item))
	{
		const DirectX::XMFLOAT2 scale = Sprite2DViewportScale(viewport);
		radiusPx = std::max(4.0f, item.radius * std::max(std::abs(scale.x), std::abs(scale.y)));
	}
	else
	{
		ImVec2 edgeX{};
		const DirectX::XMFLOAT2 px{ item.center.x + item.radius, item.center.y };
		if (ItemPointToScreen(item, camera, viewport, px, edgeX))
		{
			const float dx = edgeX.x - c.x;
			const float dy = edgeX.y - c.y;
			radiusPx = std::max(4.0f, std::sqrt(dx * dx + dy * dy));
		}
	}

	const float dx = mouse.x - c.x;
	const float dy = mouse.y - c.y;
	return (dx * dx + dy * dy) <= radiusPx * radiusPx;
}

bool sys_Collider2D::HitTestScreenPoint(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse)
{
	ImVec2 c{};
	if (!ItemCenterToScreen(item, camera, viewport, c)) return false;
	const float r = std::max(4.0f, s_debugPointSizePx);
	const float dx = mouse.x - c.x;
	const float dy = mouse.y - c.y;
	return (dx * dx + dy * dy) <= r * r;
}

bool sys_Collider2D::HitTestScreen(const Item& item, const Camera* camera, const DebugViewport& viewport, const ImVec2& mouse)
{
	if (!IsSprite2DSpace(item) && !camera) return false;

	switch (item.type)
	{
	case Collider2DShapeType::Point:
		return HitTestScreenPoint(item, camera, viewport, mouse);
	case Collider2DShapeType::Circle:
		return HitTestScreenCircle(item, camera, viewport, mouse);
	case Collider2DShapeType::Rect:
	default:
		return HitTestScreenRect(item, camera, viewport, mouse);
	}
}

bool sys_Collider2D::IsMouseInsideViewport(const DebugViewport& viewport, const ImVec2& mouse)
{
	return viewport.valid &&
		mouse.x >= viewport.x && mouse.x <= viewport.x + viewport.width &&
		mouse.y >= viewport.y && mouse.y <= viewport.y + viewport.height;
}

void sys_Collider2D::DrawDebugControlWindow(size_t totalItems, size_t drawItems)
{
	// F1でEditor UIを非表示にしている時は、Debug用ImGuiウィンドウを絶対に作らない。
	// ExportToEditorはPlay中/ImGui非表示中でも2D当たり判定の線を描くために呼ばれるので、
	// ここでImGui::Begin("Debug")してしまうと、非表示中でもDebugウィンドウだけ復活してしまう。
	//
	// GetEditorUiVisible() だけだと状態切替直後やPlay中の描画経路で古い状態を拾う可能性があるため、
	// BeginFrame(enableDocking) で決めた「このフレームでEditorウィンドウを描いてよいか」を見る。
	if (!EditorRuntimeState::IsEditorUiFrameVisible())
	{
		return;
	}

	// 念のため、EditorManager側の表示状態も確認する。
	if (!EditorRuntimeState::IsEditorUiVisible())
	{
		return;
	}

	// 2D Collider 用に別ウィンドウを作らず、既存の「Debug」ウィンドウへ追記する。
	// EditorManager 側の Debug ウィンドウ描画後に ExportToEditor から呼ばれるため、
	// 同名ウィンドウを再度 Begin して同じ Debug タブ内へ項目を追加する。
	ImGui::Begin("デバッグ###Debug");
	ImGui::Separator();
	if (ImGui::CollapsingHeader("コライダー2D デバッグ###Collider2D Debug", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("コライダー2D デバッグオーバーレイ###Collider2D Debug Overlay", &s_debugOverlayEnabled);
		ImGui::SameLine();
		ImGui::TextDisabled("XY平面=Sprite2D / XZ平面=World3D");

		ImGui::Checkbox("ゲーム画面###Game Viewport", &s_debugUseGameViewport);
		ImGui::SameLine();
		ImGui::Checkbox("クリップ###Clip", &s_debugClipToViewport);
		ImGui::Checkbox("のみ選択中###Only Selected", &s_debugOnlySelected);
		ImGui::SameLine();
		ImGui::Checkbox("ラベル###Labels", &s_debugDrawLabels);
		ImGui::Checkbox("描画無効コライダー###Draw Disabled Colliders", &s_debugDrawDisabled);

		ImGui::DragFloat("線の太さ###Line Thickness", &s_debugLineThickness, 0.05f, 1.0f, 8.0f);
		ImGui::DragFloat("点サイズ (px)###Point Size (px)", &s_debugPointSizePx, 0.2f, 2.0f, 32.0f);
		ImGui::SliderInt("円 Segments###Circle Segments", &s_debugCircleSegments, 12, 128);

		ImGui::Text("Collider2D: %d / 描画: %d", static_cast<int>(totalItems), static_cast<int>(drawItems));
		ImGui::TextColored(ImVec4(0.31f, 0.75f, 1.0f, 1.0f), "Rect");
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(0.31f, 0.86f, 0.55f, 1.0f), "Circle");
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.28f, 1.0f), "Point");
		ImGui::SameLine();
		ImGui::TextColored(ImVec4(1.0f, 0.39f, 0.27f, 1.0f), "Hit");
	}
	ImGui::End();
}

// -----------------------------------------------------------------------------
// Debugオーバーレイ
// -----------------------------------------------------------------------------
void sys_Collider2D::DrawDebugOverlay(World& world)
{
	if (!ImGui::GetCurrentContext()) return;
	if (!EditorRuntimeState::IsEditorUiFrameVisible()) return;
	if (!EditorRuntimeState::IsEditorUiVisible()) return;

	// Play中も従来どおりdebug overlayを描画する。毎frameのvector確保だけ再利用して削減する。
	static thread_local std::vector<Item> items;
	CollectItems(world, items, false, s_debugDrawDisabled);

	const Camera* camera = Camera::GetActiveCamera();
	DebugViewport viewport = ResolveDebugViewport();

	size_t drawCount = 0;
	if (s_debugOverlayEnabled && IsValidViewportDrawTarget(viewport))
	{
		const bool useClip = viewport.clip &&
			std::isfinite(viewport.x + viewport.width) &&
			std::isfinite(viewport.y + viewport.height);

		if (useClip)
		{
			viewport.drawList->PushClipRect(
				ImVec2(viewport.x, viewport.y),
				ImVec2(viewport.x + viewport.width, viewport.y + viewport.height),
				true);
		}

		for (const Item& item : items)
		{
			const bool selected = IsSelected(item.entity);
			if (!item.component) continue;
			if (!item.component->debugDraw) continue;
			if (!item.component->enabled && !s_debugDrawDisabled) continue;
			if (s_debugOnlySelected && !selected) continue;
			++drawCount;
			DrawOneDebugShape(viewport.drawList, camera, viewport, item);
		}

		if (useClip)
		{
			viewport.drawList->PopClipRect();
		}
	}

	DrawDebugControlWindow(items.size(), drawCount);
}

} // namespace ECS

namespace HRGen_sys_Collider2D
{
	static constexpr const char* kTypeKey = HOTRELOAD_TYPE_KEY(sys_Collider2D);

	static void InstallFeature(ECS::World& world)
	{
		world.AddSystem<ECS::sys_Collider2D>();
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

void Register_sys_Collider2D(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	(void)scene; // pipeline rebuild は DllManager がロード完了後に1回だけ行う。
	bool registered = false;
	if (host.RegisterEcsInstaller)
	{
		registered = HOTRELOAD_REGISTER_ECS_INSTALLER_AUTO(host, "Default", sys_Collider2D, 205, &HRGen_sys_Collider2D::InstallFeature);
	}


	HOTRELOAD_REGISTER_REBUILD_COMMAND_AUTO(host, sys_Collider2D, &HRGen_sys_Collider2D::Cmd_Rebuild);


	if (host.Log)
	{
		const std::string message = registered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS system: ", HRGen_sys_Collider2D::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsInstaller unavailable or failed: ", HRGen_sys_Collider2D::kTypeKey);
		host.Log(message.c_str());
	}
}
