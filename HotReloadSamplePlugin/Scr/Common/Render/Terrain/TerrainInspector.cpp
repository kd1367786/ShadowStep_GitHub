#include "Pch.h"
#include "Scr/Common/Render/Terrain/TerrainInspector.h"

#include "Scr/Common/Render/Terrain/cmp_TerrainRenderer.h"
#include "Scr/Common/Render/Terrain/TerrainCommon.h"
#include "Scr/Common/Render/Terrain/TerrainSerializer.h"
#include "Scr/Common/Physics/cmp_Collider.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/Core/StringUtil.h"
#include "Framework/Platform/Win32FileDialog.h"

#include <imgui_stdlib.h>

namespace ECS
{
	using namespace TerrainCommon;

	void TerrainInspector::Draw(cmp_TerrainRenderer& terrain)
	{
		terrain.SanitizeSettings();
		ImGui::Checkbox("有効###Enabled", &terrain.enabled);
		ImGui::Checkbox("Edit 地形中 Viewport###Edit Terrain In Viewport", &terrain.editEnabled);
		ImGui::ColorEdit4("地形色調###Terrain Tint", &terrain.color.x);

		DrawAreaSection(terrain);
		DrawMeshDetailSection(terrain);
		DrawRenderingPerformanceSection(terrain);
		DrawColliderSection(terrain);
		DrawBrushSection(terrain);
		DrawTextureBlendingSection(terrain);
		DrawPomSection(terrain);
		DrawHeightEditingSection(terrain);
		DrawTextureLayerSection(terrain);
		DrawFileSection(terrain);
		DrawStatus(terrain);
	}

	void TerrainInspector::DrawAreaSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("地形領域サイズ");
		if (!terrain.editorAreaInitialized)
		{
			terrain.editorAreaWidth = terrain.sizeX;
			terrain.editorAreaDepth = terrain.sizeZ;
			terrain.editorAreaInitialized = true;
		}
		ImGui::TextDisabled(
			"Terrainの幅・奥行きはここで変更してください。Transform Scaleによる拡大は使用しないでください。");
		ImGui::Text("現在の地形範囲: %.1f x %.1f world units", terrain.sizeX, terrain.sizeZ);

		int resizeModeIndex = static_cast<int>(terrain.areaResizeMode);
		static constexpr const char* resizeModeNames[] =
		{
			"既存の高さ・ペイントを引き伸ばす",
			"既存のワールド配置を維持"
		};
		if (ImGui::Combo(
			"領域の内容をリサイズ###Area Resize Content", &resizeModeIndex,
			resizeModeNames, 2))
		{
			terrain.areaResizeMode = static_cast<cmp_TerrainRenderer::AreaResizeMode>(std::clamp(
				resizeModeIndex,
				static_cast<int>(cmp_TerrainRenderer::AreaResizeMode::StretchExistingContent),
				static_cast<int>(cmp_TerrainRenderer::AreaResizeMode::PreserveWorldLayout)));
		}

		if (terrain.areaResizeMode == cmp_TerrainRenderer::AreaResizeMode::StretchExistingContent)
		{
			ImGui::TextWrapped(
				"既存の地形編集とペイントを新しい領域全体へ引き伸ばします。");
		}
		else
		{
			ImGui::TextWrapped(
				"既存の地形形状・ペイントのワールド位置を中心基準で維持します。拡大時は外側へ追加、縮小時は外側を切り取ります。");
			ImGui::Checkbox(
				"メッシュ密度を維持##TerrainArea", &terrain.areaResizePreserveMeshDensity);
			if (ImGui::IsItemHovered())
			{
				ImGui::BeginTooltip();
				ImGui::TextWrapped(
					"サンプル間隔をほぼ維持するよう、Mesh Samplesを自動調整します。");
				ImGui::EndTooltip();
			}
			ImGui::DragFloat(
				"新しい領域の高さ##TerrainArea", &terrain.areaResizeNewAreaHeight,
				0.1f, terrain.minHeight, terrain.maxHeight, "%.3f");

			const int safeFillLayer = std::clamp(
				terrain.areaResizeNewAreaLayer, 0, cmp_TerrainRenderer::kTextureLayerCount - 1);
			const char* fillPreview = terrain.textureLayers[static_cast<size_t>(safeFillLayer)].name.c_str();
			if (ImGui::BeginCombo("新しい領域のテクスチャ##TerrainArea", fillPreview))
			{
				for (int layer = 0; layer < cmp_TerrainRenderer::kTextureLayerCount; ++layer)
				{
					const bool selected = layer == safeFillLayer;
					const std::string label = std::to_string(layer) + ": " + terrain.textureLayers[static_cast<size_t>(layer)].name;
					if (ImGui::Selectable(label.c_str(), selected))
						terrain.areaResizeNewAreaLayer = layer;
					if (selected) ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}

		const float previousEditorWidth = terrain.editorAreaWidth;
		const float previousEditorDepth = terrain.editorAreaDepth;
		const bool widthEdited = ImGui::DragFloat(
			"幅 (X)##TerrainArea", &terrain.editorAreaWidth,
			1.0f, 1.0f, 8192.0f, "%.1f");
		if (widthEdited && terrain.editorLockAspectRatio && previousEditorWidth > 1.0e-5f)
		{
			terrain.editorAreaDepth = std::clamp(
				previousEditorDepth * (terrain.editorAreaWidth / previousEditorWidth),
				1.0f, 8192.0f);
		}
		const bool depthEdited = ImGui::DragFloat(
			"深さ (Z)##TerrainArea", &terrain.editorAreaDepth,
			1.0f, 1.0f, 8192.0f, "%.1f");
		if (depthEdited && terrain.editorLockAspectRatio && previousEditorDepth > 1.0e-5f)
		{
			terrain.editorAreaWidth = std::clamp(
				previousEditorWidth * (terrain.editorAreaDepth / previousEditorDepth),
				1.0f, 8192.0f);
		}
		ImGui::Checkbox("X/Z比率を固定##TerrainArea", &terrain.editorLockAspectRatio);

		terrain.editorAreaWidth = std::clamp(SafeFinite(terrain.editorAreaWidth, terrain.sizeX), 1.0f, 8192.0f);
		terrain.editorAreaDepth = std::clamp(SafeFinite(terrain.editorAreaDepth, terrain.sizeZ), 1.0f, 8192.0f);
		const bool areaPending =
			std::fabs(terrain.editorAreaWidth - terrain.sizeX) > 1.0e-5f ||
			std::fabs(terrain.editorAreaDepth - terrain.sizeZ) > 1.0e-5f;
		if (!areaPending) ImGui::BeginDisabled();
		if (ImGui::Button("地形領域 Sizeを適用###Apply Terrain Area Size"))
			terrain.SetTerrainAreaSize(terrain.editorAreaWidth, terrain.editorAreaDepth);
		if (!areaPending) ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button("領域 Inputをリセット###Reset Area Input"))
		{
			terrain.editorAreaWidth = terrain.sizeX;
			terrain.editorAreaDepth = terrain.sizeZ;
		}
		ImGui::SameLine();
		if (ImGui::Button("領域を2倍###Area x2"))
		{
			terrain.editorAreaWidth = std::min(terrain.sizeX * 2.0f, 8192.0f);
			terrain.editorAreaDepth = std::min(terrain.sizeZ * 2.0f, 8192.0f);
		}

		DrawTransformScaleConversion(terrain);
	}

	void TerrainInspector::DrawTransformScaleConversion(cmp_TerrainRenderer& terrain)
	{
		if (!terrain.m_editorWorld || !terrain.m_editorEntity.IsValid() || !terrain.m_editorWorld->IsAlive(terrain.m_editorEntity))
			return;
		auto* transform = terrain.m_editorWorld->Get<TransformComponent>(terrain.m_editorEntity);
		if (!transform) return;

		const Math::Vector3 localScale = transform->transform.scale;
		ImGui::Text("Transformローカル倍率: %.3f, %.3f, %.3f", localScale.x, localScale.y, localScale.z);
		if (!HasNonUnitScale(localScale.x, localScale.y, localScale.z)) return;

		ImGui::TextWrapped(
			"Transform Scaleはブラシ表示や物理にも影響します。一度変換してから、上の幅・奥行きを編集してください。");
		if (transform->hasParent)
		{
			ImGui::TextWrapped(
				"このEntityには親があります。この変換で親のScaleは変更されません。");
		}
		if (ImGui::Button("Transformの拡大率を地形サイズへ変換###Convert Transform Scale To Terrain Size"))
			terrain.ConvertTransformScaleToTerrainSize(*transform);
	}

	void TerrainInspector::DrawMeshDetailSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("地形メッシュ詳細");
		if (!terrain.editorResolutionInitialized)
		{
			terrain.editorResolutionX = terrain.resolutionX;
			terrain.editorResolutionZ = terrain.resolutionZ;
			terrain.editorResolutionInitialized = true;
		}
		if (!terrain.editorHeightRangeInitialized)
		{
			terrain.editorMinHeight = terrain.minHeight;
			terrain.editorMaxHeight = terrain.maxHeight;
			terrain.editorHeightRangeInitialized = true;
		}

		ImGui::TextDisabled(
			"解像度はここで仮設定し、適用時だけ再サンプリングします。ドラッグ中はGPUメッシュを再構築しません。");
		const int previousResolutionX = terrain.editorResolutionX;
		const int previousResolutionZ = terrain.editorResolutionZ;
		const bool resolutionXEdited = ImGui::DragInt(
			"メッシュサンプル X###Mesh Samples X", &terrain.editorResolutionX, 1.0f,
			kMinResolution, kMaxResolution);
		if (resolutionXEdited && terrain.editorLockResolutionRatio && previousResolutionX > 0)
		{
			terrain.editorResolutionZ = std::clamp(
				static_cast<int>(std::lround(
					static_cast<float>(previousResolutionZ) *
					static_cast<float>(terrain.editorResolutionX) /
					static_cast<float>(previousResolutionX))),
				kMinResolution, kMaxResolution);
		}
		const bool resolutionZEdited = ImGui::DragInt(
			"メッシュサンプル Z###Mesh Samples Z", &terrain.editorResolutionZ, 1.0f,
			kMinResolution, kMaxResolution);
		if (resolutionZEdited && terrain.editorLockResolutionRatio && previousResolutionZ > 0)
		{
			terrain.editorResolutionX = std::clamp(
				static_cast<int>(std::lround(
					static_cast<float>(previousResolutionX) *
					static_cast<float>(terrain.editorResolutionZ) /
					static_cast<float>(previousResolutionZ))),
				kMinResolution, kMaxResolution);
		}
		ImGui::Checkbox("固定解像度 X/Z 比率###Lock Resolution X/Z Ratio", &terrain.editorLockResolutionRatio);
		terrain.editorResolutionX = std::clamp(terrain.editorResolutionX, kMinResolution, kMaxResolution);
		terrain.editorResolutionZ = std::clamp(terrain.editorResolutionZ, kMinResolution, kMaxResolution);

		if (ImGui::Button("低解像度 33×33###Low 33 x 33"))
			terrain.editorResolutionX = terrain.editorResolutionZ = 33;
		ImGui::SameLine();
		if (ImGui::Button("中解像度 65×65###Medium 65 x 65"))
			terrain.editorResolutionX = terrain.editorResolutionZ = 65;
		ImGui::SameLine();
		if (ImGui::Button("高解像度 129×129###High 129 x 129"))
			terrain.editorResolutionX = terrain.editorResolutionZ = 129;
		ImGui::SameLine();
		if (ImGui::Button("超高解像度 257×257###Very High 257 x 257"))
			terrain.editorResolutionX = terrain.editorResolutionZ = 257;

		const size_t pendingVertexCount =
			static_cast<size_t>(terrain.editorResolutionX) * terrain.editorResolutionZ;
		const size_t pendingTriangleCount =
			static_cast<size_t>(terrain.editorResolutionX - 1) *
			static_cast<size_t>(terrain.editorResolutionZ - 1) * 2u;
		const float pendingCellX = terrain.editorAreaWidth /
			static_cast<float>(std::max(1, terrain.editorResolutionX - 1));
		const float pendingCellZ = terrain.editorAreaDepth /
			static_cast<float>(std::max(1, terrain.editorResolutionZ - 1));
		ImGui::Text(
			"変更予定: %zu vertices / %zu triangles / Cell %.3f x %.3f",
			pendingVertexCount, pendingTriangleCount, pendingCellX, pendingCellZ);
		if (terrain.editorResolutionX >= 257 || terrain.editorResolutionZ >= 257)
		{
			ImGui::TextDisabled(
				"257サンプルは詳細な地形向けです。エディタの停止を防ぐため、ブラシとColliderの更新を遅延させます。");
		}

		ImGui::DragFloatRange2(
			"Editable 高さ範囲###Editable Height Range",
			&terrain.editorMinHeight,
			&terrain.editorMaxHeight,
			0.25f,
			-10000.0f,
			10000.0f,
			"Min %.2f",
			"Max %.2f");
		terrain.editorMinHeight = std::clamp(SafeFinite(terrain.editorMinHeight, terrain.minHeight), -10000.0f, 9999.999f);
		terrain.editorMaxHeight = std::clamp(SafeFinite(terrain.editorMaxHeight, terrain.maxHeight), terrain.editorMinHeight + 0.001f, 10000.0f);

		const bool resolutionPending =
			terrain.editorResolutionX != terrain.resolutionX || terrain.editorResolutionZ != terrain.resolutionZ;
		const bool heightRangePending =
			std::fabs(terrain.editorMinHeight - terrain.minHeight) > 1.0e-6f ||
			std::fabs(terrain.editorMaxHeight - terrain.maxHeight) > 1.0e-6f;
		if (!resolutionPending && !heightRangePending) ImGui::BeginDisabled();
		if (ImGui::Button("Mesh Detail / 高さ Rangeを適用###Apply Mesh Detail / Height Range"))
		{
			if (resolutionPending)
				terrain.SetTerrainResolution(terrain.editorResolutionX, terrain.editorResolutionZ);
			if (heightRangePending)
				terrain.SetTerrainHeightRange(terrain.editorMinHeight, terrain.editorMaxHeight);
		}
		if (!resolutionPending && !heightRangePending) ImGui::EndDisabled();
		ImGui::SameLine();
		if (ImGui::Button("Mesh Detail Inputをリセット###Reset Mesh Detail Input"))
		{
			terrain.editorResolutionX = terrain.resolutionX;
			terrain.editorResolutionZ = terrain.resolutionZ;
			terrain.editorMinHeight = terrain.minHeight;
			terrain.editorMaxHeight = terrain.maxHeight;
		}

		if (ImGui::Button("Recreate White Flat 格子###Recreate White Flat Grid"))
			terrain.ResetFlat(0.0f);
		ImGui::SameLine();
		if (ImGui::Button("Queue メッシュ再生成###Queue Mesh Rebuild"))
		{
			terrain.runtimeMeshDirty = true;
			terrain.NotifyColliderGeometryChanged();
			terrain.runtimeStatus = "Terrain mesh rebuild queued for the next safe update phase.";
		}

	}

	void TerrainInspector::DrawRenderingPerformanceSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("地形 Rendering Performance");
		if (ImGui::Checkbox(
			"分割地形へ Culled Chunks###Split Terrain Into Culled Chunks",
			&terrain.enableChunkCulling))
		{
			terrain.MarkGeometryDirty();
			terrain.runtimeBuiltChunkCellSize = 0;
			terrain.runtimeStatus =
				terrain.enableChunkCulling
				? "Terrain chunk culling enabled. Chunk mesh rebuild is queued."
				: "Terrain chunk culling disabled. A single terrain mesh rebuild is queued.";
		}

		const int chunkCellSizeBefore = terrain.renderChunkCellSize;
		ImGui::SliderInt(
			"Cells 毎描画チャンク###Cells Per Render Chunk",
			&terrain.renderChunkCellSize,
			8,
			128);
		terrain.renderChunkCellSize = std::clamp(terrain.renderChunkCellSize, 8, 128);
		if (terrain.renderChunkCellSize != chunkCellSizeBefore)
		{
			terrain.runtimeStatus =
				"Terrain chunk size changed. Release the control to rebuild once.";
		}
		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			terrain.MarkGeometryDirty();
			terrain.runtimeBuiltChunkCellSize = 0;
		}

		const int effectiveChunkCells = terrain.enableChunkCulling
			? std::clamp(terrain.renderChunkCellSize, 8, 128)
			: std::max(std::max(1, terrain.resolutionX - 1), std::max(1, terrain.resolutionZ - 1));
		const int previewChunkCountX =
			std::max(1, (std::max(1, terrain.resolutionX - 1) + effectiveChunkCells - 1) /
				effectiveChunkCells);
		const int previewChunkCountZ =
			std::max(1, (std::max(1, terrain.resolutionZ - 1) + effectiveChunkCells - 1) /
				effectiveChunkCells);
		ImGui::Text(
			"描画チャンク: %d x %d = %d",
			previewChunkCountX,
			previewChunkCountZ,
			previewChunkCountX * previewChunkCountZ);
		ImGui::TextDisabled(
			"チャンクは32セルを推奨します。地形の精細さを維持しつつ、画面外チャンクをLit・Shadow・Velocityで個別に除外します。");

	}

	void TerrainInspector::DrawColliderSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("地形コライダー 詳細");

		cmp_Collider* attachedTerrainCollider = nullptr;
		if (terrain.m_editorWorld && terrain.m_editorEntity.IsValid() && terrain.m_editorWorld->IsAlive(terrain.m_editorEntity))
		{
			attachedTerrainCollider = terrain.m_editorWorld->Get<cmp_Collider>(terrain.m_editorEntity);
		}

		const bool terrainColliderConfigured =
			attachedTerrainCollider &&
			attachedTerrainCollider->enabled &&
			attachedTerrainCollider->bodyMode == ColliderBodyMode::Static &&
			attachedTerrainCollider->shape.type == Physics::ShapeType::TriMesh;
		const bool terrainColliderExact =
			terrainColliderConfigured &&
			terrain.colliderSampleLimit >= std::max(terrain.resolutionX, terrain.resolutionZ);

		if (!attachedTerrainCollider)
		{
			ImGui::TextColored(
				ImVec4(1.0f, 0.75f, 0.25f, 1.0f),
				"Terrain Collider: not attached");
		}
		else if (!terrainColliderConfigured)
		{
			ImGui::TextColored(
				ImVec4(1.0f, 0.75f, 0.25f, 1.0f),
				"Terrain Collider: attached, but not configured as Static TriMesh");
		}
		else
		{
			ImGui::Text(
				"Terrain Collider: %s",
				terrainColliderExact ? "Exact editable grid" : "Simplified editable grid");
		}

		if (ImGui::Button(
			terrainColliderExact
				? "Rebuild Exact Terrain Collider"
				: "Add / Configure Exact Terrain Collider"))
		{
			if (terrain.m_editorWorld)
				terrain.ConfigureExactTerrainCollider(*terrain.m_editorWorld, terrain.m_editorEntity);
		}
		ImGui::TextDisabled(
			"編集した高さからStatic Ground・Bump・SightのTriMeshを作成し、地形編集が落ち着いた時に1回だけ再構築します。");
		ImGui::TextDisabled(
			"Colliderのサンプル数は描画チャンクとは独立します。Exactでは編集可能な全頂点を使用します。");

		const int colliderLimitBefore = terrain.colliderSampleLimit;
		ImGui::SliderInt(
			"コライダー サンプル上限###Collider Samples Limit", &terrain.colliderSampleLimit,
			3, kMaxResolution);
		const bool colliderLimitCommitted = ImGui::IsItemDeactivatedAfterEdit();
		terrain.colliderSampleLimit = std::clamp(terrain.colliderSampleLimit, 3, kMaxResolution);
		const int colliderSamplesX = std::min(terrain.resolutionX, terrain.colliderSampleLimit);
		const int colliderSamplesZ = std::min(terrain.resolutionZ, terrain.colliderSampleLimit);
		const size_t colliderTriangles =
			static_cast<size_t>(std::max(1, colliderSamplesX - 1)) *
			static_cast<size_t>(std::max(1, colliderSamplesZ - 1)) * 2u;
		ImGui::Text(
			"実効Collider: %d x %d samples / %zu triangles",
			colliderSamplesX, colliderSamplesZ, colliderTriangles);
		if (terrain.colliderSampleLimit != colliderLimitBefore)
		{
			terrain.runtimeStatus =
				"Terrain Collider detail changed. Release the control to rebuild once.";
		}
		if (colliderLimitCommitted)
		{
			terrain.NotifyColliderGeometryChanged();
			terrain.runtimeStatus =
				"Terrain Collider rebuild queued with the new simplified sample limit.";
		}
		if (ImGui::Button("コライダー Low 33###Collider Low 33"))
		{
			terrain.colliderSampleLimit = 33;
			terrain.NotifyColliderGeometryChanged();
		}
		ImGui::SameLine();
		if (ImGui::Button("コライダー Medium 65###Collider Medium 65"))
		{
			terrain.colliderSampleLimit = 65;
			terrain.NotifyColliderGeometryChanged();
		}
		ImGui::SameLine();
		if (ImGui::Button("コライダー上限129###Collider High 129"))
		{
			terrain.colliderSampleLimit = 129;
			terrain.NotifyColliderGeometryChanged();
		}
		ImGui::TextDisabled(
			"65は軽量な近似です。プレイヤーに編集した斜面や凹凸を正確に追従させる場合はExactを使用してください。");

	}

	void TerrainInspector::DrawBrushSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("造形・ペイントブラシ");
		if (ImGui::Button("持ち上げる###Raise")) terrain.brushTool = cmp_TerrainRenderer::BrushTool::Raise;
		ImGui::SameLine();
		if (ImGui::Button("下げる###Lower")) terrain.brushTool = cmp_TerrainRenderer::BrushTool::Lower;
		ImGui::SameLine();
		if (ImGui::Button("なめらか###Smooth")) terrain.brushTool = cmp_TerrainRenderer::BrushTool::Smooth;
		ImGui::SameLine();
		if (ImGui::Button("平らにする###Flatten")) terrain.brushTool = cmp_TerrainRenderer::BrushTool::Flatten;
		ImGui::SameLine();
		if (ImGui::Button("塗るテクスチャ###Paint Texture"))
			terrain.brushTool = cmp_TerrainRenderer::BrushTool::PaintTexture;

		const char* tools[] =
		{
			"盛り上げる", "掘り下げる", "滑らかにする", "平らにする", "テクスチャを塗る"
		};
		int toolIndex = static_cast<int>(terrain.brushTool);
		if (ImGui::Combo(
			"現在 Tool###Current Tool",
			&toolIndex,
			tools,
			IM_ARRAYSIZE(tools)))
		{
			terrain.brushTool = static_cast<cmp_TerrainRenderer::BrushTool>(toolIndex);
		}

		ImGui::DragFloat(
			"Brush 半径 (ワールド Units)###Brush Radius (World Units)", &terrain.brushRadius,
			0.1f, 0.05f, 2048.0f, "%.2f");
		ImGui::DragFloat(
			"持ち上げる速度###Raise Speed", &terrain.raiseStrength,
			0.1f, 0.01f, 1000.0f, "%.2f");
		ImGui::DragFloat(
			"Lower 速度###Lower Speed", &terrain.lowerStrength,
			0.1f, 0.01f, 1000.0f, "%.2f");

		if (terrain.brushTool == cmp_TerrainRenderer::BrushTool::Smooth ||
			terrain.brushTool == cmp_TerrainRenderer::BrushTool::Flatten)
		{
			ImGui::DragFloat(
				"なめらか / Flatten 強度###Smooth / Flatten Strength",
				&terrain.brushStrength,
				0.1f,
				0.01f,
				1000.0f,
				"%.2f");
		}

		ImGui::DragFloat(
			"Brush 減衰###Brush Falloff",
			&terrain.brushFalloff,
			0.05f,
			0.05f,
			16.0f,
			"%.2f");

		if (terrain.brushTool == cmp_TerrainRenderer::BrushTool::Flatten)
		{
			ImGui::DragFloat(
				"Flatten 高さ###Flatten Height",
				&terrain.flattenHeight,
				0.05f,
				terrain.minHeight,
				terrain.maxHeight,
				"%.2f");
		}

		if (terrain.brushTool == cmp_TerrainRenderer::BrushTool::PaintTexture)
		{
			ImGui::SliderInt(
				"塗るテクスチャレイヤー###Paint Texture Layer",
				&terrain.paintLayer,
				0,
				cmp_TerrainRenderer::kTextureLayerCount - 1);
			ImGui::DragFloat(
				"塗る強度###Paint Strength",
				&terrain.paintStrength,
				0.05f,
				0.05f,
				100.0f,
				"%.2f");
		}

		ImGui::TextDisabled(
			"左ボタンを押してドラッグし続けると編集します。Shiftで盛り上げ・掘り下げを反転し、ペイント中はレイヤー0へ緩やかに戻します。");

	}

	void TerrainInspector::DrawTextureBlendingSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("テクスチャ Blending");
		DrawDirectTileSettings(terrain);
		const bool blendSettingsChanged = DrawBlendTextureSettings(terrain);
		DrawEditorUpdateBudgets(terrain);
		float buildProgress = 0.0f;
		if (terrain.surface.GetBuildProgress(buildProgress))
			ImGui::ProgressBar(buildProgress, ImVec2(-1.0f, 0.0f), "Building terrain texture");
		if (blendSettingsChanged)
		{
			terrain.SanitizeSettings();
			terrain.MarkSurfaceDirty();
			terrain.runtimeStatus =
				"Blend settings changed. The terrain texture will update before the next draw.";
		}

		static int softenIterations = 2;
		ImGui::SliderInt(
			"ぼかし回数###Soften Iterations",
			&softenIterations,
			1,
			8);
		if (ImGui::Button("Soften すべてテクスチャ Borders###Soften All Texture Borders"))
		{
			terrain.runtimePendingBorderSmoothIterations = std::clamp(
				terrain.runtimePendingBorderSmoothIterations + softenIterations, 0, 16);
			terrain.runtimeStatus =
				"Texture border smoothing queued and will run one iteration per frame.";
		}
		ImGui::SameLine();
		if (ImGui::Button("Blended テクスチャを再生成###Rebuild Blended Texture"))
		{
			terrain.MarkSurfaceDirty();
			terrain.runtimeStatus =
				"Blended terrain texture rebuild requested.";
		}
		ImGui::TextDisabled(
			"元画像のαは無視し、Terrainの最終テクスチャは常に不透明にします。");
	}

	// Direct Tile (地形全体へ焼かず、セル単位の重みでタイル表示する方式) の設定。
	void TerrainInspector::DrawDirectTileSettings(cmp_TerrainRenderer& terrain)
	{
		if (ImGui::Checkbox("直接 Tiled 基本 / 法線###Direct Tiled Base / Normal", &terrain.useDirectTiledLayers))
		{
			terrain.MarkSurfaceDirty();
			terrain.runtimeStatus = terrain.useDirectTiledLayers
				? "Direct tiled terrain requested. Base/Normal will no longer be baked across the whole terrain."
				: "Legacy baked terrain texture requested.";
		}
		int atlasResolution = terrain.directTileAtlasResolution;
		if (ImGui::SliderInt("直接タイル Atlas 解像度###Direct Tile Atlas Resolution", &atlasResolution, 128, 1024))
		{
			terrain.directTileAtlasResolution = atlasResolution;
			terrain.surface.InvalidateDirectAtlas();
			terrain.MarkSurfaceDirty();
		}
		if (ImGui::DragFloat(
			"直接タイル法線強度###Direct Tile Normal Strength", &terrain.directTileNormalStrength,
			0.02f, 0.0f, 2.0f, "%.2f"))
		{
			terrain.SanitizeSettings();
			terrain.surface.ApplyMaterialSettings(terrain);
		}
		ImGui::TextDisabled(
			"有効レイヤーが1つなら1×1アトラス、複数なら4×2を使い、1レイヤー最大512に制限します。地形が白くなる問題やGPUへの頻繁な大容量転送を防ぎます。");
	}

	// 焼き込みテクスチャの境界の柔らかさ・解像度・画素予算・タイリング原点。変えたら true。
	bool TerrainInspector::DrawBlendTextureSettings(cmp_TerrainRenderer& terrain)
	{
		bool blendSettingsChanged = false;
		blendSettingsChanged |= ImGui::DragFloat(
			"境界線柔らかさ###Border Softness",
			&terrain.textureBlendSoftness,
			0.02f,
			0.25f,
			4.0f,
			"%.2f");
		blendSettingsChanged |= ImGui::SliderInt(
			"Reference ブレンド解像度 (128 units)###Reference Blend Resolution (128 units)",
			&terrain.blendedTextureResolution,
			kMinBlendTextureResolution,
			kMaxBlendTextureResolution);
		blendSettingsChanged |= ImGui::Checkbox(
			"Keep テクスチャ詳細時地形サイズ Changes###Keep Texture Detail When Terrain Size Changes",
			&terrain.preserveBlendTexelDensity);

		// 画素密度維持は地形面積にそのまま比例するため、上限を明示的に見せる。
		if (terrain.preserveBlendTexelDensity)
		{
			int budgetSide = static_cast<int>(std::lround(
				std::sqrt(static_cast<double>(std::max(terrain.blendedTexturePixelBudget, 1)))));
			if (ImGui::SliderInt(
				"表面テクスチャ Budget (square side)###Surface Texture Budget (square side)",
				&budgetSide,
				kMinBlendTextureResolution,
				kMaxBlendTextureResolution))
			{
				terrain.blendedTexturePixelBudget = budgetSide * budgetSide;
				blendSettingsChanged = true;
			}
			ImGui::TextDisabled(
				"生成する地形テクスチャの総画素数上限です。地形を広げると面積に応じて大きくなり、上限なしでは1024×1024の地形は128×128の約64倍のCPU合成時間とメモリを消費します。上限を超えるとX/Z比率を保って縮小します。");
		}

		const auto [runtimeBlendWidth, runtimeBlendHeight] =
			terrain.surface.CalculateBlendedTextureDimensions(terrain);
		const double surfaceMegaPixels =
			static_cast<double>(runtimeBlendWidth) *
			static_cast<double>(runtimeBlendHeight) / 1048576.0;
		// Base/Normal/Height はそれぞれ RGBA8 で同じ画素数を持つ。
		int surfaceBufferCount = 1;
		if (terrain.surface.HasNormalTexture()) ++surfaceBufferCount;
		if (terrain.enablePOM && terrain.surface.HasHeightTexture()) ++surfaceBufferCount;
		ImGui::Text(
			"生成した地形テクスチャ: %d x %d  (%.2f MPx, ~%.1f MB CPU + same on GPU)",
			runtimeBlendWidth,
			runtimeBlendHeight,
			surfaceMegaPixels,
			surfaceMegaPixels * 4.0 * static_cast<double>(surfaceBufferCount));
		if (!terrain.surface.IsDirectTiledModeActive(terrain) && surfaceMegaPixels >= 1.9)
		{
			ImGui::TextColored(
				ImVec4(1.0f, 0.75f, 0.35f, 1.0f),
				"This terrain is large enough that baking one surface texture dominates its cost.");
			ImGui::SameLine();
			if (ImGui::Button("Direct Tiled Layersを使用###Use Direct Tiled Layers"))
			{
				// Direct Tile はセル単位の小さなWeight Mapだけを更新するため、
				// 合成コストが地形の広さに依存しなくなる。
				terrain.useDirectTiledLayers = true;
				blendSettingsChanged = true;
			}
		}
		ImGui::TextDisabled(
			"Base・Normal・Heightテクスチャは同じワールド密度と矩形解像度を使用します。");
		float textureOffset[2] = { terrain.textureTilingOffsetX, terrain.textureTilingOffsetZ };
		if (ImGui::DragFloat2(
			"テクスチャタイリングオフセット X/Z###Texture Tiling Offset X/Z",
			textureOffset,
			0.25f,
			-8192.0f,
			8192.0f,
			"%.2f"))
		{
			terrain.textureTilingOffsetX = textureOffset[0];
			terrain.textureTilingOffsetZ = textureOffset[1];
			blendSettingsChanged = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Anchor へ現在最小 Corner###Anchor To Current Min Corner"))
		{
			terrain.textureTilingOffsetX = terrain.sizeX * 0.5f;
			terrain.textureTilingOffsetZ = terrain.sizeZ * 0.5f;
			blendSettingsChanged = true;
		}
		return blendSettingsChanged;
	}

	// 大きい地形を編集しても固まらないよう、1フレームあたりの更新量を制限する設定。
	void TerrainInspector::DrawEditorUpdateBudgets(cmp_TerrainRenderer& terrain)
	{
		ImGui::DragFloat(
			"テクスチャプレビュー 間隔###Texture Preview Interval",
			&terrain.texturePreviewInterval,
			0.005f,
			1.0f / 60.0f,
			0.5f,
			"%.3f sec");
		ImGui::DragFloat(
			"高さプレビュー 間隔###Height Preview Interval",
			&terrain.geometryPreviewInterval,
			0.005f,
			1.0f / 120.0f,
			0.5f,
			"%.3f sec");
		ImGui::Checkbox("Realtime Geometry プレビュー###Realtime Geometry Preview", &terrain.realtimeGeometryPreview);
		ImGui::TextDisabled(
			"有効時は変更チャンクを最大60fpsで更新します。無効時は従来の広域Terrain用更新制限を使います。");
		ImGui::DragFloat(
			"エディタ Geometry Budget###Editor Geometry Budget",
			&terrain.editorGeometryTimeBudgetMs,
			0.05f,
			0.10f,
			4.0f,
			"%.2f ms");
		ImGui::SliderInt(
			"エディタ Chunks 毎フレーム###Editor Chunks Per Frame",
			&terrain.editorGeometryMaxChunksPerFrame,
			1,
			16);
		ImGui::DragFloat(
			"コライダー Idle 再生成遅延###Collider Idle Rebuild Delay",
			&terrain.colliderRebuildIdleDelay,
			0.05f,
			0.0f,
			3.0f,
			"%.2f sec");
		ImGui::DragFloat(
			"ストロークの飛び防止###Stroke Jump Guard",
			&terrain.strokeDiscontinuityDistanceMultiplier,
			0.25f,
			2.0f,
			32.0f,
			"%.2f x radius");
		ImGui::TextDisabled(
			"広いTerrainの編集では、1フレームで更新する変更済み描画チャンク数を制限します。Colliderの再構築は入力停止まで待ち、不自然に飛んだレイヒットの間は補間しません。");
		ImGui::DragInt(
			"表面ピクセル毎フレーム###Surface Pixels Per Frame",
			&terrain.surfaceBuildPixelBudget,
			1024.0f,
			4096,
			262144);
		ImGui::DragFloat(
			"表面 CPU 時間毎フレーム###Surface CPU Time Per Frame",
			&terrain.surfaceBuildTimeBudgetMs,
			0.1f,
			0.1f,
			8.0f,
			"%.1f ms");
		ImGui::TextDisabled(
			"両方の上限を適用します。1.5ms制限により、Base・Normal・Heightの大きな合成でエディタのフレーム時間を使い切ることを防ぎます。");
	}

	void TerrainInspector::DrawPomSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("地形 POM");
		const bool pomEnabledBefore = terrain.enablePOM;
		bool pomSettingsChanged = ImGui::Checkbox("地形 POMを有効化###Enable Terrain POM", &terrain.enablePOM);
		pomSettingsChanged |= ImGui::DragFloat(
			"POM 高さ拡大率###POM Height Scale",
			&terrain.pomHeightScale,
			0.00025f,
			0.0f,
			0.03f,
			"%.5f");
		pomSettingsChanged |= ImGui::DragFloat(
			"POM 最小レイヤー###POM Min Layers",
			&terrain.pomMinLayers,
			0.25f,
			1.0f,
			64.0f,
			"%.1f");
		pomSettingsChanged |= ImGui::DragFloat(
			"POM 最大レイヤー###POM Max Layers",
			&terrain.pomMaxLayers,
			0.25f,
			1.0f,
			64.0f,
			"%.1f");
		pomSettingsChanged |= ImGui::DragFloat(
			"POM 最大 UV オフセット###POM Max UV Offset",
			&terrain.pomMaxTexCoordOffset,
			0.0001f,
			0.0f,
			0.02f,
			"%.5f");
		if (pomSettingsChanged)
		{
			terrain.SanitizeSettings();
			if (pomEnabledBefore != terrain.enablePOM)
			{
				// Height composition is skipped while POM is disabled.
				// Enabling it requests one blend update; numeric changes only update Material.
				if (terrain.enablePOM)
				{
					terrain.surface.RequestSourceReload();
					terrain.MarkSurfaceDirty();
				}
				terrain.surface.ApplyMaterialSettings(terrain);
			}
			else
			{
				terrain.surface.ApplyMaterialSettings(terrain);
			}
		}
		if (terrain.enablePOM && !terrain.surface.HasAnyHeightTextureConfigured(terrain))
		{
			ImGui::TextDisabled(
				"POMは有効ですが、どのレイヤーにもHeightテクスチャがありません。下でグレースケールのHeight PNGを指定し、レイヤーを再読み込みしてください。");
		}
		else
		{
			ImGui::TextDisabled(
				"黒は低い・平坦、白は高い部分を表します。Height画像はBaseと同じペイント重みとタイルサイズを使います。");
		}

	}

	void TerrainInspector::DrawHeightEditingSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("Detailed 高さ Editing");
		ImGui::DragFloat(
			"高さステップ###Height Step",
			&terrain.inspectorHeightStep,
			0.05f,
			0.001f,
			10000.0f,
			"%.3f");
		if (ImGui::Button("地形全体を持ち上げる###Raise Entire Terrain"))
			terrain.OffsetAllHeights(std::fabs(terrain.inspectorHeightStep));
		ImGui::SameLine();
		if (ImGui::Button("Lower 全体地形###Lower Entire Terrain"))
			terrain.OffsetAllHeights(-std::fabs(terrain.inspectorHeightStep));
		ImGui::DragFloat(
			"設定全体高さ###Set Entire Height",
			&terrain.inspectorSetHeight,
			0.05f,
			terrain.minHeight,
			terrain.maxHeight,
			"%.3f");
		if (ImGui::Button("Entire 高さを適用###Apply Entire Height"))
			terrain.SetAllHeights(terrain.inspectorSetHeight);

	}

	void TerrainInspector::DrawTextureLayerSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("地面テクスチャレイヤー");
		const char* preview =
			terrain.textureLayers[static_cast<size_t>(terrain.paintLayer)].name.c_str();
		if (ImGui::BeginCombo("選択中レイヤー###Selected Layer", preview))
		{
			for (int i = 0; i < cmp_TerrainRenderer::kTextureLayerCount; ++i)
			{
				const bool selected = terrain.paintLayer == i;
				std::string label =
					std::to_string(i) + ": " +
					terrain.textureLayers[static_cast<size_t>(i)].name;
				if (ImGui::Selectable(label.c_str(), selected))
					terrain.paintLayer = i;
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}

		auto& layer =
			terrain.textureLayers[static_cast<size_t>(terrain.paintLayer)];
		bool tintChanged = false;
		bool pathEdited = false;
		bool reloadTextureNow = false;
		bool uvChanged = false;

		ImGui::PushID(terrain.paintLayer);
		ImGui::InputText("レイヤー 名前###Layer Name", &layer.name);
		tintChanged |= ImGui::ColorEdit3("レイヤー 色調###Layer Tint", &layer.tint.x);

		pathEdited |= DrawTexturePathField("Base Texture", "Base", layer.baseTexturePath, reloadTextureNow);
		pathEdited |= DrawTexturePathField("Normal Texture", "Normal", layer.normalTexturePath, reloadTextureNow);
		ImGui::TextDisabled(
			"NormalマップはBaseテクスチャと同じレイヤー重み・ワールドタイル設定で合成します。");
		pathEdited |= DrawTexturePathField("Height Texture (POM)", "Height", layer.heightTexturePath, reloadTextureNow);

		uvChanged |= ImGui::DragFloat(
			"テクスチャタイルワールドサイズ###Texture Tile World Size",
			&layer.tileWorldSize,
			0.1f,
			0.05f,
			4096.0f,
			"%.2f");
		ImGui::PopID();

		if (tintChanged || uvChanged)
		{
			if (tintChanged)
			{
				terrain.surface.InvalidateDirectAtlas();
			}
			terrain.MarkSurfaceDirty();
			terrain.runtimeStatus = terrain.useDirectTiledLayers
				? "Layer appearance changed. Direct tiled terrain resources will update next frame."
				: "Layer appearance changed. The opaque blended texture will update next frame.";
		}

		if (pathEdited && !reloadTextureNow)
		{
			terrain.runtimeStatus =
				"Texture path changed. Press Apply / Reload Selected Texture.";
		}

		if (ImGui::Button("/ Reload 選択中テクスチャを適用###Apply / Reload Selected Texture"))
			reloadTextureNow = true;

		if (reloadTextureNow)
		{
			terrain.surface.RequestSourceReload();
			terrain.surface.ReloadLayerTextures(terrain);
		}

		ImGui::SameLine();
		if (ImGui::Button("選択中のテクスチャで地形を塗る###Fill Terrain With Selected Texture"))
		{
			terrain.FillLayer(terrain.paintLayer);
			terrain.runtimeStatus =
				"Terrain fill changed. The blended texture will update next frame.";
		}

		ImGui::TextDisabled(
			"レイヤー0は純白です。Base・Normal・Heightは同じペイント重みとタイルサイズを使います。レイヤーに画像を指定し、GameのビューポートでPaint Textureを使って編集します。");

	}

	bool TerrainInspector::DrawTexturePathField(const char* label, const char* id, std::string& path, bool& reloadNow)
	{
		bool edited = ImGui::InputText(label, &path);
		ImGui::PushID(id);
		ImGui::SameLine();
		if (ImGui::Button("参照###Browse"))
		{
			std::string candidate = path;
			if (Win32FileDialog::OpenTextureFileDialog(nullptr, candidate))
			{
				path = StringUtil::NormalizeSlashesCopy(candidate);
				edited = true;
				reloadNow = true;
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("クリア###Clear"))
		{
			path.clear();
			edited = true;
			reloadNow = true;
		}
		ImGui::PopID();
		return edited;
	}

	void TerrainInspector::DrawFileSection(cmp_TerrainRenderer& terrain)
	{
		ImGui::SeparatorText("地形 Assets");
		ImGui::InputText("プリセット JSON パス###Preset JSON Path", &terrain.terrainPresetPath);
		if (ImGui::Button("取り込み地形プリセット###Import Terrain Preset"))
		{
			terrain.terrainPresetPath = NormalizeTerrainDataPath(terrain.terrainPresetPath, "terrain_preset.json");
			TerrainSerializer::LoadTerrainPreset(terrain, terrain.terrainPresetPath);
		}
		ImGui::SameLine();
		if (ImGui::Button("書き出し地形プリセット JSON###Export Terrain Preset JSON"))
		{
			terrain.terrainPresetPath = NormalizeTerrainDataPath(terrain.terrainPresetPath, "terrain_preset.json");
			terrain.runtimeStatus = TerrainSerializer::SaveTerrainPreset(terrain, terrain.terrainPresetPath)
				? "Terrain preset JSON exported under Data/Render."
				: "Terrain preset JSON export failed.";
		}
		ImGui::TextDisabled(
			"個別JSONは自動作成しません。シーンは通常どおりData/Sceneへ保存され、TerrainプリセットはExportボタンを押した時だけ書き出します。");

		ImGui::SeparatorText("PNGハイトマップ");
		ImGui::InputText("高さ PNG パス###Height PNG Path", &terrain.heightPngPath);
		if (ImGui::Button("取り込み高さ PNG###Import Height PNG"))
		{
			terrain.heightPngPath = NormalizeTerrainAssetPath(terrain.heightPngPath, "height.png");
			TerrainSerializer::LoadHeightPng(terrain, terrain.heightPngPath);
		}
		ImGui::SameLine();
		if (ImGui::Button("書き出し高さ PNG###Export Height PNG"))
		{
			terrain.heightPngPath = NormalizeTerrainAssetPath(terrain.heightPngPath, "height.png");
			terrain.runtimeStatus = TerrainSerializer::SaveHeightPng(terrain, terrain.heightPngPath)
				? "Height PNG exported under Asset/Terrain."
				: "Height PNG export failed.";
		}
		ImGui::TextDisabled(
			"16bitグレースケールPNGです。画像サイズをResolution X×Resolution Zに合わせてください。");

		ImGui::InputText("レイヤー PNG パス###Layer PNG Path", &terrain.layerPngPath);
		if (ImGui::Button("取り込みレイヤー PNG###Import Layer PNG"))
		{
			terrain.layerPngPath = NormalizeTerrainAssetPath(terrain.layerPngPath, "layers.png");
			TerrainSerializer::LoadLayerPng(terrain, terrain.layerPngPath);
		}
		ImGui::SameLine();
		if (ImGui::Button("書き出しレイヤー PNG###Export Layer PNG"))
		{
			terrain.layerPngPath = NormalizeTerrainAssetPath(terrain.layerPngPath, "layers.png");
			terrain.runtimeStatus = TerrainSerializer::SaveLayerPng(terrain, terrain.layerPngPath)
				? "Layer PNG exported under Asset/Terrain."
				: "Layer PNG export failed.";
		}
		ImGui::TextDisabled(
			"PNGには互換性のため主レイヤー番号を保存します。滑らかな重みは通常のシーン／Entity JSON内へコンパクトに保存します。");
	}

	void TerrainInspector::DrawStatus(cmp_TerrainRenderer& terrain)
	{
		ImGui::Separator();
		ImGui::TextWrapped("%s", terrain.runtimeStatus.c_str());
		ImGui::Text(
			"サンプル数: %zu / セル数: %zu / 形状更新番号: %llu / 表面更新番号: %llu",
			terrain.heights.size(),
			terrain.cellLayers.size(),
			static_cast<unsigned long long>(terrain.geometryRevision),
			static_cast<unsigned long long>(terrain.surfaceRevision));
	}
}
