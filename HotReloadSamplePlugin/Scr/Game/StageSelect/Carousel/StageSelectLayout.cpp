#include "Pch.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLayout.h"
#include <imgui_internal.h>
#include <imgui_stdlib.h>
#include "Scr/Game/StageSelect/cmp_StageSelectCarousel.h"
#include "Scr/Game/StageSelect/cmp_StageSelectDomeTransition.h"
#include "Scr/Common/Render/cmp_ModelRenderer.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Scr/Game/Stage/StageProgressContext.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Scr/Common/Render/cmp_SpriteRenderer.h"
#include "Scr/Common/Render/cmp_StringRender.h"
#include "Framework/Shader/SpriteShader/Sprite2DCanvas.h"
#include "Framework/Shader/SpriteShader/SpriteShader.h"
#include "Scr/Game/Shader/StageCrystalShader/StageCrystalShader.h"
#include "Scr/Game/Ui/cmp_PersonaBackdrop.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectCommon.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockState.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectLockDraw.h"
#include "Scr/Game/StageSelect/Carousel/StageSelectProgress.h"

using namespace StageSelectSignals;

namespace StageSelectRuntime
{
	int WrapIndex(long long value, int count)
	{
		if (count <= 0) return 0;
		long long wrapped = value % count;
		if (wrapped < 0) wrapped += count;
		return static_cast<int>(wrapped);
	}
	void EmitSelected(ECS::World& world, ECS::Entity entity, int index)
	{
		switch (index)
		{
		case 0: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected1); break;
		case 1: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected2); break;
		case 2: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected3); break;
		case 3: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected4); break;
		case 4: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected5); break;
		case 5: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected6); break;
		case 6: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected7); break;
		case 7: NODEGRAPH_SIGNAL(world, entity, StageSelectCarouselSelected8); break;
		default: break;
		}
	}
	namespace
	{

	void MarkTransformDirty(ECS::TransformComponent& tr)
	{
		tr.transform.matrixMode = false;
		tr.transform.MarkDirty();
		tr.dirty = true;
	}

	// ドームを画面へ投影した結果。名前とロックUIの位置・大きさのもとになる。
	struct DomeProjection
	{
		ImVec2 ndc{};       // ドームの見た目の中心
		float radiusNdcY = 0.0f;  // 画面上の半径。NDCのY方向で測る。
		bool valid = false;
	};

	DomeProjection ProjectDome(
		const cmp_StageSelectCarousel& carousel,
		const Math::Vector3& origin,
		float rail)
	{
		DomeProjection out{};
		const cmp_StageSelectCarousel::DomeLayout layout = carousel.ResolveLayout(rail);
		if (!layout.visible) return out;

		// ドームモデルは半径1・高さ1の半球を想定。実寸は基準スケール×構図の倍率。
		const float worldHeight = carousel.domeBaseScale.y * layout.scale;
		const Math::Vector3 basePos = origin + layout.offset;
		const Math::Vector3 topPos(basePos.x, basePos.y + worldHeight, basePos.z);

		ImVec2 baseNdc{};
		ImVec2 topNdc{};
		if (!ProjectToNdc(basePos, baseNdc)) return out;
		if (!ProjectToNdc(topPos, topNdc)) return out;

		out.ndc = ImVec2((baseNdc.x + topNdc.x) * 0.5f, (baseNdc.y + topNdc.y) * 0.5f);
		// 半球なので「高さ = 半径」。画面上の高さをそのまま半径として使う。
		out.radiusNdcY = std::fabs(topNdc.y - baseNdc.y);
		out.valid = true;
		return out;
	}

	// ステージ名とロックUIのEntityを、担当ドームに合わせて動かす。
	// ImGuiで描かず既存のcmp_StringRender / cmp_SpriteRendererをそのまま使うので、
	// フォントや色や鎖の組み方はシーン側で自由に作り込める。
	void DriveUiEntities(
		ECS::World& world,
		const cmp_StageSelectCarousel& carousel,
		const Math::Vector3& origin,
		int count,
		bool customLockDraw)
	{
		if (!carousel.driveNameEntities && !carousel.driveLockUi) return;

		const float halfWidth = Sprite2DCanvas::Width() * 0.5f;
		const float halfHeight = Sprite2DCanvas::Height() * 0.5f;
		if (!(halfWidth > 1.0f) || !(halfHeight > 1.0f)) return;

		for (int i = 0; i < count; ++i)
		{
			const size_t index = static_cast<size_t>(i);
			const float rail = carousel.RailCoordinate(i, carousel.runtimeVisualIndex);
			const DomeProjection dome = ProjectDome(carousel, origin, rail);

			if (carousel.driveNameEntities)
			{
				const std::string& nameEntityName = carousel.nameEntityNames[index];
				if (!nameEntityName.empty())
				{
					const ECS::Entity entity = ResolveNamedEntity(world, ECS::Entity{}, nameEntityName);
					if (entity.IsValid() && world.IsAlive(entity))
					{
						auto* text = world.Get<ECS::cmp_StringRender>(entity);
						// 画面の端にかかる名前は出さない（文字が途中で切れて「-1」のように見えるため）。
						const bool onScreen = dome.valid && std::fabs(dome.ndc.x) < 0.84f;
						if (text) text->enabled = onScreen;

						if (dome.valid)
						{
							if (auto* tr = world.Get<ECS::TransformComponent>(entity))
							{
								// 横だけドームに追従させ、縦はセレクトラインの高さで固定する。
								const float sizeFactor = std::clamp(carousel.SizeFactor(rail), 0.0f, 1.0f);
								const float scale = carousel.nameNeighborScale
									+ (carousel.nameSelectedScale - carousel.nameNeighborScale) * sizeFactor;

								tr->transform.position = Math::Vector3(
									dome.ndc.x * halfWidth + carousel.nameOffsetX,
									carousel.nameBarY,
									tr->transform.position.z);
								tr->transform.scale = Math::Vector3(scale, scale, 1.0f);
								MarkTransformDirty(*tr);
							}
							if (text && carousel.nameOverrideText)
							{
								const std::string& label = carousel.entryLabels[index];
								if (text->text != label) text->text = label;
							}
						}
					}
				}
			}
		}

		// ロックUIは1つだけ。シーンのTransformには触れず、表示の出し入れだけをここで行う。
		// Play中の動き・色・縁取りは sys_StageSelectLockFx が同じ配置を使って描く。
		if (carousel.driveLockUi)
		{
			ApplyLockUiProgress(world, carousel, customLockDraw);
		}
	}
	}

	void ApplyLayout(ECS::World& world, ECS::Entity self, cmp_StageSelectCarousel& carousel, bool customLockDraw)
	{
		const auto* selfTransform = world.Get<ECS::TransformComponent>(self);
		const Math::Vector3 origin = selfTransform
			? selfTransform->transform.position
			: Math::Vector3(0.0f, 0.0f, 0.0f);

		const int count = std::clamp(carousel.entryCount, 1, cmp_StageSelectCarousel::kMaxEntries);
		for (int i = 0; i < count; ++i)
		{
			const std::string& domeName = carousel.domeEntityNames[static_cast<size_t>(i)];
			if (domeName.empty()) continue;

			const ECS::Entity domeEntity = ResolveNamedEntity(world, ECS::Entity{}, domeName);
			if (!domeEntity.IsValid() || !world.IsAlive(domeEntity)) continue;

			auto* domeTransform = world.Get<ECS::TransformComponent>(domeEntity);
			if (!domeTransform) continue;

			const float rail = carousel.RailCoordinate(i, carousel.runtimeVisualIndex);
			const cmp_StageSelectCarousel::DomeLayout layout = carousel.ResolveLayout(rail);

			domeTransform->transform.position = origin + layout.offset;
			const float scale = layout.visible ? layout.scale : 0.0f;
			domeTransform->transform.scale = Math::Vector3(
				carousel.domeBaseScale.x * scale,
				carousel.domeBaseScale.y * scale,
				carousel.domeBaseScale.z * scale);
			MarkTransformDirty(*domeTransform);
		}

		DriveUiEntities(world, carousel, origin, count, customLockDraw);
	}
	int PickDomeAtNdc(const cmp_StageSelectCarousel& carousel, const Math::Vector3& origin, const ImVec2& pointerNdc)
	{
		const float halfWidth = Sprite2DCanvas::Width() * 0.5f;
		const float halfHeight = Sprite2DCanvas::Height() * 0.5f;
		if (!(halfWidth > 1.0f) || !(halfHeight > 1.0f)) return -1;

		const int count = std::clamp(carousel.entryCount, 1, cmp_StageSelectCarousel::kMaxEntries);
		int best = -1;
		float bestRail = FLT_MAX;
		for (int i = 0; i < count; ++i)
		{
			if (carousel.domeEntityNames[static_cast<size_t>(i)].empty()) continue;
			const float rail = carousel.RailCoordinate(i, carousel.runtimeVisualIndex);
			const DomeProjection dome = ProjectDome(carousel, origin, rail);
			if (!dome.valid) continue;
			// 薄く消えかけているドームは押せない扱いにする。
			if (carousel.ResolveVisibility(rail, carousel.visibleNeighbors) < 0.35f) continue;

			// 半球は横幅が高さの2倍。中心(高さの中ほど)から、横は半径、縦は半径の8割を当たりにする。
			const float radiusPx = dome.radiusNdcY * halfHeight;
			if (!(radiusPx > 2.0f)) continue;
			const float dx = (pointerNdc.x - dome.ndc.x) * halfWidth / radiusPx;
			const float dy = (pointerNdc.y - dome.ndc.y) * halfHeight / (radiusPx * 0.8f);
			if (dx * dx + dy * dy > 1.0f) continue;

			// 重なっている時は手前（選択に近い方）を優先する。
			const float railAbs = std::fabs(rail);
			if (railAbs < bestRail)
			{
				bestRail = railAbs;
				best = i;
			}
		}
		return best;
	}

	float DomeStepNdcX(const cmp_StageSelectCarousel& carousel, const Math::Vector3& origin)
	{
		constexpr float kFallback = 0.6f;
		const DomeProjection center = ProjectDome(carousel, origin, 0.0f);
		if (!center.valid) return kFallback;
		// 次のステージが見えていればそちら、見えなければ前のステージとの隔たりを使う。
		const DomeProjection next = ProjectDome(carousel, origin, 1.0f);
		if (next.valid && std::fabs(next.ndc.x - center.ndc.x) > 0.05f) return next.ndc.x - center.ndc.x;
		const DomeProjection prev = ProjectDome(carousel, origin, -1.0f);
		if (prev.valid && std::fabs(center.ndc.x - prev.ndc.x) > 0.05f) return center.ndc.x - prev.ndc.x;
		return kFallback;
	}

	void DrawHint(const cmp_StageSelectCarousel& carousel)
	{
		if (!carousel.enabled || carousel.hint.empty()) return;
		// パッドで操作している間は、パッドのボタンで案内する。
		static const std::string kPadHint = "十字キー / 左スティック: ステージ選択   A: 決定";
		const std::string& hint = KEY.IsGamepadActive() ? kPadHint : carousel.hint;
		const CarouselViewport viewport = ResolveViewport();
		if (!viewport.valid || !viewport.drawList) return;

		const float scale = ResolveUiScale(viewport);
		ImFont* font = ImGui::GetFont();
		const float fontSize = ImGui::GetFontSize() * 1.25f * scale;
		const ImVec2 hintSize = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, hint.c_str());

		// 斜めに切った紫の札へ白文字を載せ、後ろへ白い札を少しずらして重ねる。
		const float padX = 34.0f * scale;
		const float padY = 9.0f * scale;
		const float skew = 16.0f * scale;
		const float boxW = hintSize.x + padX * 2.0f;
		const float boxH = hintSize.y + padY * 2.0f;
		const float left = viewport.x + viewport.width - boxW - 36.0f * scale;
		const float top = viewport.y + viewport.height - boxH - 26.0f * scale;

		const auto quad = [&](float ox, float oy, ImU32 color)
			{
				viewport.drawList->AddQuadFilled(
					ImVec2(left + skew + ox, top + oy),
					ImVec2(left + boxW + skew + ox, top + oy),
					ImVec2(left + boxW - skew + ox, top + boxH + oy),
					ImVec2(left - skew + ox, top + boxH + oy),
					color);
			};
		quad(7.0f * scale, 6.0f * scale, IM_COL32(255, 255, 255, 235));
		quad(0.0f, 0.0f, IM_COL32(64, 20, 112, 240));

		viewport.drawList->AddText(font, fontSize,
			ImVec2(left + padX, top + padY),
			IM_COL32(255, 255, 255, 255), hint.c_str());
	}
	namespace
	{


	float MaxAxisScale(const DirectX::XMMATRIX& m)
	{
		using namespace DirectX;
		const float sx = XMVectorGetX(XMVector3Length(m.r[0]));
		const float sy = XMVectorGetX(XMVector3Length(m.r[1]));
		const float sz = XMVectorGetX(XMVector3Length(m.r[2]));
		const float s = (std::max)((std::max)(sx, sy), sz);
		return std::isfinite(s) ? s : 0.0f;
	}


	bool NameLooksLikeCrystal(const std::string& name)
	{
		if (name.find("水晶") != std::string::npos) return true;
		std::string lower = name;
		std::transform(lower.begin(), lower.end(), lower.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return lower.find("crystal") != std::string::npos;
	}
	}

	bool ResolveCrystalFit(ECS::World& world, ECS::Entity dome, const cmp_StageSelectCarousel& carousel, CrystalFit& out)
	{
		using namespace DirectX;
		const auto* tr = world.Get<ECS::TransformComponent>(dome);
		const auto* renderer = world.Get<ECS::cmp_ModelRenderer>(dome);
		if (!tr || !renderer || !renderer->enabled) return false;

		//このコンポーネントがついているentityの座標
		const XMMATRIX entityWorld = tr->transform.GetMatrix();
		//座標の最大スケールを取得
		const float entityScale = MaxAxisScale(entityWorld);
		if (!(entityScale > 1.0e-5f)) return false;

		// ステージ画像のパーツ。SetDomePreview と同じ探し方にして、差し替えた絵と必ず一致させる。
		int imagePart = -1;
		for (size_t i = 0; i < renderer->m_partOverrides.size(); ++i)
		{
			if (renderer->m_partOverrides[i].baseColorTexturePath.find("Stageview") != std::string::npos)
			{
				imagePart = static_cast<int>(i);
				break;
			}
		}
		if (imagePart < 0 && !renderer->m_partOverrides.empty()) imagePart = 0;
		if (imagePart >= 0)
		{
			out.imagePath = renderer->m_partOverrides[static_cast<size_t>(imagePart)].baseColorTexturePath;
		}
		out.crystalPart = imagePart;

		XMVECTOR localCenter = XMVectorSet(carousel.crystalLocalCenter.x, carousel.crystalLocalCenter.y, carousel.crystalLocalCenter.z, 1.0f);
		float localRadius = carousel.crystalLocalRadius;

		const ModelData* data = carousel.crystalAutoFit ? renderer->GetModelDataRaw() : nullptr;
		if (data)
		{
			const auto& nodes = data->GetNodes();
			const auto& parts = data->GetMeshParts();

			// ノード名で水晶を探し、無ければステージ画像のパーツを使う。
			int crystalPart = -1;
			for (size_t i = 0; i < parts.size(); ++i)
			{
				const int nodeIndex = parts[i].nodeIndex;
				if (nodeIndex >= 0 && nodeIndex < static_cast<int>(nodes.size()) &&
					NameLooksLikeCrystal(nodes[static_cast<size_t>(nodeIndex)].name))
				{
					crystalPart = static_cast<int>(i);
					break;
				}
			}
			if (crystalPart < 0 && imagePart >= 0 && imagePart < static_cast<int>(parts.size())) crystalPart = imagePart;
			if (crystalPart >= 0) out.crystalPart = crystalPart;

			if (crystalPart >= 0)
			{
				const auto& part = parts[static_cast<size_t>(crystalPart)];
				if (part.mesh.HasBounds())
				{
					// 描画（StandardShader）と同じく、ノードのローカル行列を親へ向かって掛けていく。
					XMMATRIX nodeAbs = XMMatrixIdentity();
					int nodeIndex = part.nodeIndex;
					for (int guard = 0; nodeIndex >= 0 && nodeIndex < static_cast<int>(nodes.size()) && guard < 256; ++guard)
					{
						const auto& node = nodes[static_cast<size_t>(nodeIndex)];
						nodeAbs = nodeAbs * XMLoadFloat4x4(&node.world);
						nodeIndex = node.parent;
					}
					const XMFLOAT3& c = part.mesh.GetBoundsCenter();
					const float nodeScale = MaxAxisScale(nodeAbs);
					const float r = part.mesh.GetBoundsRadius() * nodeScale;
					const XMVECTOR center = XMVector3TransformCoord(XMVectorSet(c.x, c.y, c.z, 1.0f), nodeAbs);
					if (std::isfinite(r) && r > 1.0e-5f && !XMVector3IsNaN(center) && !XMVector3IsInfinite(center))
					{
						localCenter = center;
						localRadius = r;
					}
				}
			}
		}

		// 台座に対して大きすぎると頭でっかちに見えるので、一回り小さくして台座の上面に座らせる。
		// メッシュの水晶は消して描くので、元の大きさ・位置に縛られない。
		const float meshRadius = localRadius;
		localRadius *= carousel.crystalSizeScale;
		if (carousel.crystalSeatOnBase)
		{
			// ほんの少しだけ沈めて、台座の縁に乗っているように見せる（浮いて見えるのを防ぐ）。
			localCenter = XMVectorSetY(localCenter, carousel.crystalBaseTopLocalY + localRadius * 0.97f);
		}
		else
		{
			// 下端の高さはそのままにして縮める。
			localCenter = XMVectorSetY(localCenter, XMVectorGetY(localCenter) - (meshRadius - localRadius));
		}

		const XMVECTOR worldCenter = XMVector3TransformCoord(localCenter, entityWorld);
		XMStoreFloat3(&out.center, worldCenter);
		out.radius = localRadius * entityScale * carousel.crystalRadiusScale;

		if (carousel.crystalBaseRadiusLocal > 0.0f)
		{
			const XMVECTOR baseLocal = XMVectorSet(XMVectorGetX(localCenter), carousel.crystalBaseTopLocalY, XMVectorGetZ(localCenter), 1.0f);
			XMStoreFloat3(&out.baseCenter, XMVector3TransformCoord(baseLocal, entityWorld));
			out.baseRadius = carousel.crystalBaseRadiusLocal * entityScale;
			out.hasBase = std::isfinite(out.baseRadius) && out.baseRadius > 1.0e-5f;
		}
		return std::isfinite(out.center.x) && std::isfinite(out.center.y) && std::isfinite(out.center.z) &&
			std::isfinite(out.radius) && out.radius > 1.0e-5f;
	}
	namespace
	{

	// メッシュの水晶パーツを出し入れする。軸フェード（カメラ距離・最低アルファ0）で全画素を間引くと、
	// モデルやマテリアルの構成を変えずにそのパーツだけ消せる。
	constexpr float kHiddenFadeStart = -2.0f;

	constexpr float kHiddenFadeEnd = -1.0f;
	}

	void SyncCrystalMeshVisibility(ECS::World& world, const cmp_StageSelectCarousel& carousel)
	{
		const bool hide = carousel.enabled && carousel.crystalEnabled && carousel.crystalHideMesh;
		const int count = carousel.EntryCountSafe();
		for (int i = 0; i < count; ++i)
		{
			const std::string& domeName = carousel.domeEntityNames[static_cast<size_t>(i)];
			if (domeName.empty()) continue;
			const ECS::Entity dome = ResolveNamedEntity(world, ECS::Entity{}, domeName);
			if (!dome.IsValid() || !world.IsAlive(dome)) continue;
			auto* renderer = world.Get<ECS::cmp_ModelRenderer>(dome);
			if (!renderer) continue;

			CrystalFit fit{};
			ResolveCrystalFit(world, dome, carousel, fit);
			if (fit.crystalPart < 0 || fit.crystalPart >= static_cast<int>(renderer->m_partOverrides.size())) continue;
			auto& ov = renderer->m_partOverrides[static_cast<size_t>(fit.crystalPart)];

			const bool hiddenNow = ov.axisFadeMode == 5 && ov.axisFadeStart == kHiddenFadeStart && ov.axisFadeEnd == kHiddenFadeEnd;
			if (hide == hiddenNow) continue;
			if (hide)
			{
				ov.overrideSurfaceSettings = true;
				ov.axisFadeMode = 5;
				ov.axisFadeStart = kHiddenFadeStart;
				ov.axisFadeEnd = kHiddenFadeEnd;
				ov.axisFadeCurve = 1.0f;
				ov.axisFadeMinAlpha = 0.0f;
			}
			else
			{
				ov.axisFadeMode = 0;
				ov.axisFadeStart = 0.0f;
				ov.axisFadeEnd = -1.0f;
			}
			renderer->ApplyAllMaterialOverrides();
		}
	}
	CrystalCanvasAnchor ResolveSelectedCrystalAnchor(ECS::World& world, const cmp_StageSelectCarousel& carousel)
	{
		CrystalCanvasAnchor out{};
		if (!carousel.enabled || !carousel.crystalEnabled || !carousel.lockWrapCrystal) return out;
		const Camera* camera = Camera::GetActiveCamera();
		if (!camera) return out;
		const int index = std::clamp(carousel.runtimeSelectedIndex, 0, carousel.EntryCountSafe() - 1);
		const std::string& domeName = carousel.domeEntityNames[static_cast<size_t>(index)];
		if (domeName.empty()) return out;
		const ECS::Entity dome = ResolveNamedEntity(world, ECS::Entity{}, domeName);
		if (!dome.IsValid() || !world.IsAlive(dome)) return out;
		CrystalFit fit{};
		if (!ResolveCrystalFit(world, dome, carousel, fit)) return out;

		using namespace DirectX;
		const auto& cam = camera->GetCameraMatrix();
		const auto& proj = camera->GetProjMatrix();
		if (!(std::fabs(proj._22) > 1.0e-6f)) return out;
		const XMVECTOR forward = XMVector3Normalize(XMVectorSet(cam._31, cam._32, cam._33, 0.0f));
		const XMVECTOR toCenter = XMVectorSubtract(XMLoadFloat3(&fit.center), XMVectorSet(cam._41, cam._42, cam._43, 1.0f));
		const float depth = XMVectorGetX(XMVector3Dot(toCenter, forward));
		if (depth <= fit.radius) return out;

		ImVec2 ndc{};
		if (!ProjectToNdc(Math::Vector3(fit.center.x, fit.center.y, fit.center.z), ndc)) return out;
		const float halfWidth = Sprite2DCanvas::Width() * 0.5f;
		const float halfHeight = Sprite2DCanvas::Height() * 0.5f;
		out.x = ndc.x * halfWidth;
		out.y = ndc.y * halfHeight;
		out.radius = fit.radius * proj._22 / depth * halfHeight;
		out.valid = std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.radius) && out.radius > 2.0f;
		return out;
	}
}
