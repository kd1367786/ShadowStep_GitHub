#include "Pch.h"
#include "Scr/Common/Render/cmp_DeformableModelRenderer.h"

#include "Framework/ECS/ECSComponentFactory.h"
#include "Framework/ECS/Components/Move/TransformComponent.h"
#include "Framework/HotReload/HotReloadRegistrationHelpers.h"
#include "Framework/NodeGraph/NodeGraphFunctionRegistry.h"
#include "Framework/Core/Logger.h"

namespace HRGen_cmp_DeformableModelRenderer
{
	static constexpr const char* kDisplayName = ECS_COMPONENT_TYPE_KEY(cmp_DeformableModelRenderer);
	static constexpr const char* kTypeKey = kDisplayName;
	static constexpr int kOrder = 301;
	static constexpr ECS::Editor::ComponentCategory kCategory =
		ECS::Editor::ComponentCategory::Render;

	static bool Has(ECS::World& w, ECS::Entity e)
	{
		return w.Has<ECS::cmp_DeformableModelRenderer>(e);
	}

	static void Add(ECS::World& w, ECS::Entity e)
	{
		if (!w.Has<ECS::TransformComponent>(e))
		{
			w.Emplace<ECS::TransformComponent>(e);
		}

		if (!w.Has<ECS::cmp_DeformableModelRenderer>(e))
		{
			auto* c = w.Emplace<ECS::cmp_DeformableModelRenderer>(e);
			if (auto* old = w.Get<ECS::cmp_ModelRenderer>(e))
			{
				static_cast<ECS::cmp_ModelRenderer&>(*c) = *old;
				w.Remove<ECS::cmp_ModelRenderer>(e);
			}
			if (c) c->MarkSplitDirty();
		}
	}

	static void Remove(ECS::World& w, ECS::Entity e)
	{
		// Deformable は追加時に通常の cmp_ModelRenderer を置き換える。
		// そのまま消すとモデル自体も消え、さらに分割済みGPUリソースの解放がここで走って
		// エディタが重くなることがあるため、静的な ModelRenderer として残してから外す。
		if (auto* deform = w.Get<ECS::cmp_DeformableModelRenderer>(e))
		{
			if (!w.Has<ECS::cmp_ModelRenderer>(e))
			{
				if (auto* plain = w.Emplace<ECS::cmp_ModelRenderer>(e))
				{
					deform->CopyAsPlainModelRendererTo(*plain);
				}
			}

			// 分割済みGPUリソースをInspector操作中に即時解放すると、ドライバ待ちで固まることがある。
			// 参照を退避して、このRemove操作では通常モデルへ差し替えてから外す。
			static std::vector<ECS::cmp_ModelRenderer::ModelHandle> s_retiredDeformModels;
			s_retiredDeformModels.emplace_back(deform->model);
			if (deform->m_unsplitSourceModel)
			{
				deform->model = deform->m_unsplitSourceModel;
			}
			else
			{
				deform->model = std::monostate{};
			}
		}
		w.Remove<ECS::cmp_DeformableModelRenderer>(e);
	}

	static void Draw(ECS::World& w, ECS::Entity e)
	{
		if (auto* c = w.Get<ECS::cmp_DeformableModelRenderer>(e))
		{
			c->ExposeToEditor();
		}
	}

	static bool SaveMain(ECS::World& w, ECS::Entity e, Json& out)
	{
		auto* c = w.Get<ECS::cmp_DeformableModelRenderer>(e);
		if (!c) return false;
		c->SaveData(out);
		return true;
	}

	static void Load(ECS::World& w, ECS::Entity e, const Json& in)
	{
		auto* c = w.Get<ECS::cmp_DeformableModelRenderer>(e);
		if (!c) c = w.Emplace<ECS::cmp_DeformableModelRenderer>(e);
		if (c) c->LoadData(in);
	}
}


namespace HRGen_cmp_DeformableModelRendererNodeGraph
{
	static void ConfigureGlobalWindGust(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Global Wind Gust";
		node.moveX = 1.0f;
		node.moveY = 0.0f;
		node.moveZ = 0.0f;
		node.moveSpeed = 1.0f;      // strength
		node.waitSeconds = 2.0f;    // duration
		node.motionSpeed = 1.0f;    // speed scale
		node.cooldownSeconds = 0.0f;
	}

	static void ConfigureStopGlobalWind(Debug::NodeGraph::NodeGraphNode& node)
	{
		node.title = "Stop Global Wind";
		node.cooldownSeconds = 0.0f;
	}

	static void DrawGlobalWindGustInspector(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		auto& node = *context.node;

		ImGui::TextWrapped("全DeformableModelRendererの Wind / Wave / Wind+Wave に共通の風入力を出します。各モデル側の React To Program / Node Wind がONのときだけ反応します。");

		float dir[2] = { node.moveX, node.moveZ };
		if (ImGui::DragFloat2("風方向 XZ###Wind Direction XZ", dir, 0.01f, -1.0f, 1.0f, "%.3f"))
		{
			node.moveX = dir[0];
			node.moveZ = dir[1];
		}
		ImGui::DragFloat("強度###Strength", &node.moveSpeed, 0.01f, 0.0f, 8.0f, "%.2f");
		ImGui::DragFloat("所要時間###Duration", &node.waitSeconds, 0.05f, 0.0f, 60.0f, "%.2f sec");
		ImGui::DragFloat("速度拡大率###Speed Scale", &node.motionSpeed, 0.01f, 0.0f, 8.0f, "%.2f");
		ImGui::DragFloat("クールダウン###Cooldown", &node.cooldownSeconds, 0.01f, 0.0f, 60.0f, "%.2f sec");

		const auto wind = ECS::cmp_DeformableModelRenderer::GlobalWind();
		ImGui::SeparatorText("現在実行時風");
		ImGui::Text("方向: %.2f, %.2f", wind.directionX, wind.directionZ);
		ImGui::Text("強さ: %.2f", ECS::cmp_DeformableModelRenderer::GetGlobalWind01());
		ImGui::Text("残り時間: %.2f秒", wind.remainingSeconds);

		if (ImGui::Button("現在の突風をプレビュー###Preview This Gust"))
		{
			ECS::cmp_DeformableModelRenderer::RequestGlobalWind(
				node.moveX,
				node.moveZ,
				node.moveSpeed,
				node.waitSeconds,
				node.motionSpeed);
		}
		ImGui::SameLine();
		if (ImGui::Button("風を停止###Stop Wind"))
		{
			ECS::cmp_DeformableModelRenderer::StopGlobalWind();
		}
	}

	static void DrawStopGlobalWindInspector(Debug::NodeGraph::FunctionContext& context)
	{
		ImGui::TextWrapped("現在出ている共通風入力を止めます。モデル個別の通常Amplitude/Speed設定は消しません。");
		if (context.node)
		{
			ImGui::DragFloat("クールダウン###Cooldown", &context.node->cooldownSeconds, 0.01f, 0.0f, 60.0f, "%.2f sec");
		}
		const auto wind = ECS::cmp_DeformableModelRenderer::GlobalWind();
		ImGui::Text("現在: 強さ %.2f / 残り %.2f秒", ECS::cmp_DeformableModelRenderer::GetGlobalWind01(), wind.remainingSeconds);
	}

	static void ExecuteGlobalWindGust(Debug::NodeGraph::FunctionContext& context)
	{
		if (!context.node) return;
		const auto& node = *context.node;
		ECS::cmp_DeformableModelRenderer::RequestGlobalWind(
			node.moveX,
			node.moveZ,
			node.moveSpeed,
			node.waitSeconds,
			node.motionSpeed);
	}

	static void ExecuteStopGlobalWind(Debug::NodeGraph::FunctionContext&)
	{
		ECS::cmp_DeformableModelRenderer::StopGlobalWind();
	}

	static void RegisterNodeGraphFunctions(uint64_t ownerId, HotReload::HostContext& host)
	{
		auto& registry = Debug::NodeGraph::NodeGraphFunctionRegistry::Instance();

		registry.RegisterRaw(
			"Nature.GlobalWindGust",
			"Global Wind Gust",
			"Nature / Wind",
			"Wind/Wave/Wind+Waveへ共通の風入力を出します。",
			10,
			ownerId,
			&ConfigureGlobalWindGust,
			&DrawGlobalWindGustInspector,
			&ExecuteGlobalWindGust);

		registry.RegisterRaw(
			"Nature.StopGlobalWind",
			"Stop Global Wind",
			"Nature / Wind",
			"共通の風入力を停止します。",
			20,
			ownerId,
			&ConfigureStopGlobalWind,
			&DrawStopGlobalWindInspector,
			&ExecuteStopGlobalWind);

		if (host.Log)
		{
			host.Log("Registered DeformableModelRenderer wind NodeGraph functions.");
		}
	}
}

void Register_cmp_DeformableModelRenderer(HotReload::HostContext& host, HotReload::SceneContext& scene)
{
	const uint64_t ownerId = host.AllocateOwnerId ? static_cast<uint64_t>(host.AllocateOwnerId()) : 0ull;

	bool editorRegistered = HOTRELOAD_REGISTER_ECS_EDITOR_COMPONENT_CATEGORY_AUTO(
		host,
		cmp_DeformableModelRenderer,
		HRGen_cmp_DeformableModelRenderer::kCategory,
		HRGen_cmp_DeformableModelRenderer::kOrder,
		&HRGen_cmp_DeformableModelRenderer::Has,
		&HRGen_cmp_DeformableModelRenderer::Add,
		&HRGen_cmp_DeformableModelRenderer::Remove,
		&HRGen_cmp_DeformableModelRenderer::Draw);

	auto& factory = ECS::ECSComponentFactory::Instance();
	factory.RegisterRawOwned(
		HRGen_cmp_DeformableModelRenderer::kTypeKey,
		HRGen_cmp_DeformableModelRenderer::kOrder,
		ownerId,
		&HRGen_cmp_DeformableModelRenderer::Has,
		&HRGen_cmp_DeformableModelRenderer::Add,
		&HRGen_cmp_DeformableModelRenderer::SaveMain,
		&HRGen_cmp_DeformableModelRenderer::Load,
		&HRGen_cmp_DeformableModelRenderer::Remove);

	HRGen_cmp_DeformableModelRendererNodeGraph::RegisterNodeGraphFunctions(ownerId, host);

	if (host.Log)
	{
		const std::string message = editorRegistered
			? HotReload::MakePrefixedLabel("Registered HotReload ECS component: ", HRGen_cmp_DeformableModelRenderer::kTypeKey)
			: HotReload::MakePrefixedLabel("RegisterEcsEditorComponent unavailable or failed: ", HRGen_cmp_DeformableModelRenderer::kTypeKey);
		host.Log(message.c_str());
	}

	(void)scene;
}


namespace ECS
{
	void cmp_DeformableModelRenderer::SaveData(Json& json) const
	{
				cmp_ModelRenderer::SaveData(json);
				json["deformable_enableMeshSplit"] = enableMeshSplit;
				json["deformable_splitLevel"] = splitLevel;
				json["deformable_splitTargetPart"] = splitTargetPart;
				json["deformable_deformTargetPart"] = deformTargetPart;
				json["deformable_useSplitPartSelection"] = useSplitPartSelection;
				json["deformable_useDeformPartSelection"] = useDeformPartSelection;
				json["deformable_splitTargetParts"] = splitTargetParts;
				json["deformable_deformTargetParts"] = deformTargetParts;
				json["deformable_skipSkinnedMeshSplit"] = skipSkinnedMeshSplit;
				json["deformable_useDynamicSplitMesh"] = useDynamicSplitMesh;
				json["deformable_smoothSplitNormals"] = smoothSplitNormals;
				json["deformable_smoothSplitNormalEpsilon"] = smoothSplitNormalEpsilon;
				json["deformable_maxSplitGeneratedVertices"] = maxSplitGeneratedVertices;
				json["deformable_autoBuildSplitMesh"] = autoBuildSplitMesh;
				json["deformable_runtimeBuildSplitInUpdate"] = runtimeBuildSplitInUpdate;
				json["deformable_runtimeLockSplitAfterFirstBuild"] = runtimeLockSplitAfterFirstBuild;
				json["deformable_enableDistanceLod"] = enableDistanceLod;
				json["deformable_lodCloseDistance"] = lodCloseDistance;
				json["deformable_lodNearDistance"] = lodNearDistance;
				json["deformable_lodHysteresis"] = lodHysteresis;
				json["deformable_lodCloseSplitLevel"] = lodCloseSplitLevel;
				json["deformable_lodNearSplitLevel"] = lodNearSplitLevel;
				json["deformable_lodFarSplitLevel"] = lodFarSplitLevel;
				json["deformable_lodCloseEnableDeform"] = lodCloseEnableDeform;
				json["deformable_lodNearEnableDeform"] = lodNearEnableDeform;
				json["deformable_lodFarEnableDeform"] = lodFarEnableDeform;
				json["deformable_enableShaderDeform"] = enableShaderDeform;
				json["deformable_runtimeForceShaderDeform"] = runtimeForceShaderDeform;
				json["deformable_runtimeAdvanceWhenEntityUpdateStopped"] = runtimeAdvanceWhenEntityUpdateStopped;
				json["deformable_runtimeDeformTimeScale"] = runtimeDeformTimeScale;
				json["deformable_runtimeForceLodForDeform"] = runtimeForceLodForDeform;
				json["deformable_runtimeGpuSafeMode"] = runtimeGpuSafeMode;
				json["deformable_runtimeSkipVelocityPass"] = runtimeSkipVelocityPass;
				json["deformable_runtimeSuppressDxrRegistration"] = runtimeSuppressDxrRegistration;
				json["deformable_runtimeSafeMaxWindAmplitude"] = runtimeSafeMaxWindAmplitude;
				json["deformable_runtimeSafeMaxWaveAmplitude"] = runtimeSafeMaxWaveAmplitude;
				json["deformable_runtimeSafeMaxFrequency"] = runtimeSafeMaxFrequency;
				json["deformable_runtimeSafeMaxSplitLevel"] = runtimeSafeMaxSplitLevel;
				json["deformable_deformMode"] = deformMode;
				json["deformable_amplitude"] = amplitude;
				json["deformable_frequency"] = frequency;
				json["deformable_speed"] = speed;
				json["deformable_directionX"] = directionX;
				json["deformable_directionZ"] = directionZ;
				json["deformable_phaseOffset"] = phaseOffset;
				json["deformable_windHeightMask"] = windHeightMask;
				json["deformable_windMaskAxis"] = windMaskAxis;
				json["deformable_windAnchorMode"] = windAnchorMode;
				json["deformable_windMaskPower"] = windMaskPower;
				json["deformable_windHeightRangeScale"] = windHeightRangeScale;
				json["deformable_windBaseInfluence"] = windBaseInfluence;
				json["deformable_windRootPinRatio"] = windRootPinRatio;
				json["deformable_windVectorBlend"] = windVectorBlend;
				json["deformable_reactToGlobalWind"] = reactToGlobalWind;
				json["deformable_globalWindResponse"] = globalWindResponse;
				json["deformable_waveNormalStrength"] = waveNormalStrength;
				json["deformable_enableWaterMaterial"] = enableWaterMaterial;
				json["deformable_useAlphaBlendTransparency"] = useAlphaBlendTransparency;
				json["deformable_waterOpacity"] = waterOpacity;
				json["deformable_waterTransmission"] = waterTransmission;
				json["deformable_waterTintStrength"] = waterTintStrength;
				json["deformable_enableWaterSparkle"] = enableWaterSparkle;
				json["deformable_waterSparkleIntensity"] = waterSparkleIntensity;
				json["deformable_waterSparkleWorldScale"] = waterSparkleWorldScale;
				json["deformable_waterSparkleSharpness"] = waterSparkleSharpness;
				json["deformable_waterReflectionRoughness"] = waterReflectionRoughness;
			}
}


namespace ECS
{
	void cmp_DeformableModelRenderer::LoadData(const Json& json)
	{
				cmp_ModelRenderer::LoadData(json);
				enableMeshSplit = json.value("deformable_enableMeshSplit", enableMeshSplit);
				splitLevel = json.value("deformable_splitLevel", splitLevel);
				splitTargetPart = json.value("deformable_splitTargetPart", splitTargetPart);
				deformTargetPart = json.value("deformable_deformTargetPart", deformTargetPart);
				useSplitPartSelection = json.value("deformable_useSplitPartSelection", useSplitPartSelection);
				useDeformPartSelection = json.value("deformable_useDeformPartSelection", useDeformPartSelection);
				splitTargetParts = json.value("deformable_splitTargetParts", splitTargetParts);
				deformTargetParts = json.value("deformable_deformTargetParts", deformTargetParts);
				skipSkinnedMeshSplit = json.value("deformable_skipSkinnedMeshSplit", skipSkinnedMeshSplit);
				useDynamicSplitMesh = json.value("deformable_useDynamicSplitMesh", useDynamicSplitMesh);
				smoothSplitNormals = json.value("deformable_smoothSplitNormals", smoothSplitNormals);
				smoothSplitNormalEpsilon = json.value("deformable_smoothSplitNormalEpsilon", smoothSplitNormalEpsilon);
				maxSplitGeneratedVertices = json.value("deformable_maxSplitGeneratedVertices", maxSplitGeneratedVertices);
				maxSplitGeneratedVertices = std::clamp(maxSplitGeneratedVertices, 3000, 300000);
				autoBuildSplitMesh = json.value("deformable_autoBuildSplitMesh", autoBuildSplitMesh);
				runtimeBuildSplitInUpdate = json.value("deformable_runtimeBuildSplitInUpdate", runtimeBuildSplitInUpdate);
				runtimeLockSplitAfterFirstBuild = json.value("deformable_runtimeLockSplitAfterFirstBuild", runtimeLockSplitAfterFirstBuild);
				enableDistanceLod = json.value("deformable_enableDistanceLod", enableDistanceLod);
				lodCloseDistance = json.value("deformable_lodCloseDistance", lodCloseDistance);
				lodNearDistance = json.value("deformable_lodNearDistance", lodNearDistance);
				lodHysteresis = json.value("deformable_lodHysteresis", lodHysteresis);
				lodCloseSplitLevel = json.value("deformable_lodCloseSplitLevel", lodCloseSplitLevel);
				lodNearSplitLevel = json.value("deformable_lodNearSplitLevel", lodNearSplitLevel);
				lodFarSplitLevel = json.value("deformable_lodFarSplitLevel", lodFarSplitLevel);
				lodCloseEnableDeform = json.value("deformable_lodCloseEnableDeform", lodCloseEnableDeform);
				lodNearEnableDeform = json.value("deformable_lodNearEnableDeform", lodNearEnableDeform);
				lodFarEnableDeform = json.value("deformable_lodFarEnableDeform", lodFarEnableDeform);
				enableShaderDeform = json.value("deformable_enableShaderDeform", enableShaderDeform);
				runtimeForceShaderDeform = json.value("deformable_runtimeForceShaderDeform", runtimeForceShaderDeform);
				runtimeAdvanceWhenEntityUpdateStopped = json.value("deformable_runtimeAdvanceWhenEntityUpdateStopped", runtimeAdvanceWhenEntityUpdateStopped);
				runtimeDeformTimeScale = std::clamp(json.value("deformable_runtimeDeformTimeScale", runtimeDeformTimeScale), 0.0f, 16.0f);
				runtimeForceLodForDeform = std::clamp(json.value("deformable_runtimeForceLodForDeform", runtimeForceLodForDeform), 0, 3);
				runtimeGpuSafeMode = json.value("deformable_runtimeGpuSafeMode", runtimeGpuSafeMode);
				runtimeSkipVelocityPass = json.value("deformable_runtimeSkipVelocityPass", runtimeSkipVelocityPass);
				runtimeSuppressDxrRegistration = json.value("deformable_runtimeSuppressDxrRegistration", runtimeSuppressDxrRegistration);
				runtimeSafeMaxWindAmplitude = json.value("deformable_runtimeSafeMaxWindAmplitude", runtimeSafeMaxWindAmplitude);
				runtimeSafeMaxWaveAmplitude = json.value("deformable_runtimeSafeMaxWaveAmplitude", runtimeSafeMaxWaveAmplitude);
				runtimeSafeMaxFrequency = json.value("deformable_runtimeSafeMaxFrequency", runtimeSafeMaxFrequency);
				runtimeSafeMaxSplitLevel = json.value("deformable_runtimeSafeMaxSplitLevel", runtimeSafeMaxSplitLevel);
				deformMode = json.value("deformable_deformMode", deformMode);
				amplitude = json.value("deformable_amplitude", amplitude);
				frequency = json.value("deformable_frequency", frequency);
				speed = json.value("deformable_speed", speed);
				directionX = json.value("deformable_directionX", directionX);
				directionZ = json.value("deformable_directionZ", directionZ);
				phaseOffset = json.value("deformable_phaseOffset", phaseOffset);
				windHeightMask = json.value("deformable_windHeightMask", windHeightMask);
				windMaskAxis = json.value("deformable_windMaskAxis", windMaskAxis);
				windAnchorMode = json.value("deformable_windAnchorMode", windAnchorMode);
				windMaskPower = json.value("deformable_windMaskPower", windMaskPower);
				windHeightRangeScale = json.value("deformable_windHeightRangeScale", windHeightRangeScale);
				windBaseInfluence = json.value("deformable_windBaseInfluence", windBaseInfluence);
				windRootPinRatio = json.value("deformable_windRootPinRatio", windRootPinRatio);
				windVectorBlend = json.value("deformable_windVectorBlend", windVectorBlend);
				reactToGlobalWind = json.value("deformable_reactToGlobalWind", reactToGlobalWind);
				globalWindResponse = json.value("deformable_globalWindResponse", globalWindResponse);
				waveNormalStrength = json.value("deformable_waveNormalStrength", waveNormalStrength);
				enableWaterMaterial = json.value("deformable_enableWaterMaterial", enableWaterMaterial);
				useAlphaBlendTransparency = json.value("deformable_useAlphaBlendTransparency", useAlphaBlendTransparency);
				waterOpacity = json.value("deformable_waterOpacity", waterOpacity);
				waterTransmission = json.value("deformable_waterTransmission", waterTransmission);
				waterTintStrength = json.value("deformable_waterTintStrength", waterTintStrength);
				enableWaterSparkle = json.value("deformable_enableWaterSparkle", enableWaterSparkle);
				waterSparkleIntensity = std::clamp(json.value("deformable_waterSparkleIntensity", waterSparkleIntensity), 0.0f, 8.0f);
				waterSparkleWorldScale = std::clamp(json.value("deformable_waterSparkleWorldScale", waterSparkleWorldScale), 0.1f, 300.0f);
				waterSparkleSharpness = std::clamp(json.value("deformable_waterSparkleSharpness", waterSparkleSharpness), 4.0f, 512.0f);
				waterReflectionRoughness = std::clamp(json.value("deformable_waterReflectionRoughness", waterReflectionRoughness), 0.005f, 0.25f);

				auto safeFloat = [](float v, float fallback, float minValue, float maxValue)
				{
					if (!std::isfinite(v)) v = fallback;
					return std::clamp(v, minValue, maxValue);
				};

				splitLevel = std::clamp(splitLevel, 1, 64);
				lodCloseSplitLevel = std::clamp(lodCloseSplitLevel, 1, 64);
				lodNearSplitLevel = std::clamp(lodNearSplitLevel, 1, 64);
				lodFarSplitLevel = std::clamp(lodFarSplitLevel, 1, 64);
				lodCloseDistance = safeFloat(lodCloseDistance, 12.0f, 0.0f, 100000.0f);
				lodNearDistance = safeFloat(lodNearDistance, 35.0f, 0.0f, 100000.0f);
				lodHysteresis = safeFloat(lodHysteresis, 3.0f, 0.0f, 10000.0f);
				if (lodNearDistance < lodCloseDistance)
				{
					lodNearDistance = lodCloseDistance;
				}

				deformMode = std::clamp(deformMode, 0, 3);
				amplitude = safeFloat(amplitude, 0.045f, 0.0f, 8.0f);
				frequency = safeFloat(frequency, 2.2f, 0.0001f, 64.0f);
				speed = safeFloat(speed, 1.55f, 0.0f, 32.0f);
				directionX = safeFloat(directionX, 1.0f, -1.0e6f, 1.0e6f);
				directionZ = safeFloat(directionZ, 0.0f, -1.0e6f, 1.0e6f);
				phaseOffset = safeFloat(phaseOffset, 0.0f, -1000000.0f, 1000000.0f);
				smoothSplitNormalEpsilon = safeFloat(smoothSplitNormalEpsilon, 0.0001f, 1.0e-6f, 1.0f);
				runtimeDeformTimeScale = safeFloat(runtimeDeformTimeScale, 1.0f, 0.0f, 16.0f);
				runtimeSafeMaxWindAmplitude = safeFloat(runtimeSafeMaxWindAmplitude, 1.25f, 0.0f, 8.0f);
				runtimeSafeMaxWaveAmplitude = safeFloat(runtimeSafeMaxWaveAmplitude, 2.50f, 0.0f, 8.0f);
				runtimeSafeMaxFrequency = safeFloat(runtimeSafeMaxFrequency, 32.0f, 0.0001f, 64.0f);
				runtimeSafeMaxSplitLevel = std::clamp(runtimeSafeMaxSplitLevel, 0, 64);

				windHeightMask = safeFloat(windHeightMask, 1.0f, 0.0f, 1.0f);
				windMaskAxis = std::clamp(windMaskAxis, 0, 3);
				windAnchorMode = std::clamp(windAnchorMode, 0, 2);
				windMaskPower = safeFloat(windMaskPower, 1.0f, 0.05f, 8.0f);
				windHeightRangeScale = safeFloat(windHeightRangeScale, 1.0f, 0.05f, 10.0f);
				windBaseInfluence = safeFloat(windBaseInfluence, 0.0f, 0.0f, 1.0f);
				windRootPinRatio = safeFloat(windRootPinRatio, 0.0f, 0.0f, 0.95f);
				windVectorBlend = safeFloat(windVectorBlend, 0.0f, 0.0f, 1.0f);
				globalWindResponse = safeFloat(globalWindResponse, 1.0f, 0.0f, 4.0f);
				waveNormalStrength = safeFloat(waveNormalStrength, 0.35f, 0.0f, 1.0f);

				waterOpacity = safeFloat(waterOpacity, 0.72f, 0.05f, 1.0f);
				waterTransmission = safeFloat(waterTransmission, 0.35f, 0.0f, 1.0f);
				waterTintStrength = safeFloat(waterTintStrength, 0.56f, 0.0f, 1.0f);
				waterSparkleIntensity = safeFloat(waterSparkleIntensity, 1.35f, 0.0f, 8.0f);
				waterSparkleWorldScale = safeFloat(waterSparkleWorldScale, 24.0f, 0.1f, 300.0f);
				waterSparkleSharpness = safeFloat(waterSparkleSharpness, 48.0f, 4.0f, 512.0f);
				waterReflectionRoughness = safeFloat(waterReflectionRoughness, 0.075f, 0.005f, 0.25f);

				m_unsplitSourceModel.reset();
				m_unsplitSourcePath.clear();
				m_usingSplitModel = false;
				MarkSplitDirty();
			}
}


namespace ECS
{
	void cmp_DeformableModelRenderer::ExposeToEditor()
	{
		DrawDeformSettings();

		ImGui::Separator();
		DrawBaseRendererSection();
	}

	void cmp_DeformableModelRenderer::DrawDeformSettings()
	{
		if (!ImGui::CollapsingHeader("メッシュ分割 / 風 / 波変形###Mesh Split / Wind / Wave Deform", ImGuiTreeNodeFlags_DefaultOpen))
			return;

		ImGui::TextDisabled("草・葉・布のような看板・水面向けです。分割メッシュは設定変更時だけ再構築し、揺れは頂点シェーダーで処理します。");
		ImGui::TextDisabled("既定では安全のため無効です。まずプリセットを使い、分割や変形の対象パーツだけ選択してください。");

		DrawDebugPreviewSection();

		const auto data = GetModelDataShared();
		const size_t partCount = data ? data->GetMeshParts().size() : 0u;
		ClampPartIndex(splitTargetPart, partCount);
		ClampPartIndex(deformTargetPart, partCount);
		DrawPresetButtons(partCount);

		DrawTargetPartsSection();
		DrawDistanceLodSection();
		DrawMeshSplitSection();
		DrawDeformMotionSection();
		DrawNodeWindSection();
		DrawWindMaskSection();
		DrawWaterMaterialSection();
	}

	void cmp_DeformableModelRenderer::DrawDebugPreviewSection()
	{
		if (ImGui::CollapsingHeader("0. デバッグプレビューを再生###0. Debug Preview Play", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::TextDisabled("エディタ・デバッグモードのまま風・波の変形を再生します。ゲーム進行と物理は動きません。");

			if (!debugPreviewPlaying)
			{
				if (ImGui::Button("Previewを再生###Play Preview"))
				{
					StartDeformDebugPreview();
				}
			}
			else
			{
				if (ImGui::Button("一時停止プレビュー###Pause Preview"))
				{
					PauseDeformDebugPreview();
				}
			}

			ImGui::SameLine();
			if (ImGui::Button("/ Resetを停止###Stop / Reset"))
			{
				PauseDeformDebugPreview();
				ResetDeformDebugPreview();
			}

			ImGui::SameLine();
			if (ImGui::Button("ステップ 1 フレーム###Step 1 Frame"))
			{
				PauseDeformDebugPreview();
				StepEditorDebugPreview();
			}

			ImGui::DragFloat("プレビュー 速度###Preview Speed", &debugPreviewSpeed, 0.05f, 0.0f, 16.0f, "%.2fx");
			ImGui::DragFloat("ステップ秒###Step Seconds", &debugPreviewStepSeconds, 1.0f / 600.0f, 0.0f, 1.0f, "%.4f");
			ImGui::Checkbox("自動有効化シェーダー 変形 ON Play###Auto Enable Shader Deform On Play", &debugPreviewAutoEnableOnPlay);
			ImGui::Checkbox("力 LOD 中 Previewing###Force LOD While Previewing", &debugPreviewForceCloseLod);

			if (debugPreviewForceCloseLod)
			{
				const char* lodItems[] = { "近距離: すべて揺らす", "中距離: 揺れを軽減", "遠距離: 原則停止" };
				debugPreviewForcedLod = std::clamp(debugPreviewForcedLod, 0, 2);
				ImGui::Combo("プレビュー LOD###Preview LOD", &debugPreviewForcedLod, lodItems, IM_ARRAYSIZE(lodItems));
			}

			ImGui::Text("プレビュー: %s", debugPreviewPlaying ? "Playing" : "Paused");
			ImGui::Text("変形時間: %.3f  前回: %.3f", deformTime, prevDeformTime);
			ImGui::Text("現在のLOD: %s  距離: %.2f  分割: %d",
				(m_runtimeDistanceLod == 0) ? "Close" : (m_runtimeDistanceLod == 1) ? "Near" : "Far",
				m_runtimeCameraDistance,
				GetEffectiveSplitLevel());

			if (!enableShaderDeform || deformMode == static_cast<int>(DeformMode::None))
			{
				ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f),
					"Shader Deform is OFF. Press Play Preview with Auto Enable ON, or enable it in Deform Motion.");
			}
			else if (!IsShaderDeformActiveForCurrentLod())
			{
				ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f),
					"Current LOD disables Wind/Wave. Use Force LOD While Previewing or enable Apply Wind/Wave for this LOD.");
			}
		}
	}

	void cmp_DeformableModelRenderer::DrawTargetPartsSection()
	{
		auto data = GetModelDataShared(); const std::vector<ModelData::MeshPart>* parts = data ? &data->GetMeshParts() : nullptr;
		if (ImGui::CollapsingHeader("1. 対象部位###1. Target Parts", ImGuiTreeNodeFlags_DefaultOpen))
		{
			if (!parts)
			{
				ImGui::TextDisabled("対象パーツを選ぶ前にモデルを読み込んでください。");
			}
			else
			{
				DrawPartSelectionEditor(*data, 
					"Split Parts",
					"These parts are subdivided. Use this only on parts that need extra vertices, such as leaves or water surfaces.",
					useSplitPartSelection,
					splitTargetPart,
					splitTargetParts,
					true);

				DrawPartSelectionEditor(*data, 
					"Deform / Moving Parts",
					"Only these parts move in the shader. For trees, select leaves and keep the trunk unchecked.",
					useDeformPartSelection,
					deformTargetPart,
					deformTargetParts,
					false);

				if (ImGui::Button("分割パーツを移動対象へコピー###Copy Split Parts To Moving Parts"))
				{
					useDeformPartSelection = useSplitPartSelection;
					deformTargetPart = splitTargetPart;
					deformTargetParts = splitTargetParts;
				}
				ImGui::SameLine();
				if (ImGui::Button("Leaves のみ Helper###Leaves Only Helper"))
				{
					useSplitPartSelection = true;
					useDeformPartSelection = true;
					splitTargetParts.clear();
					deformTargetParts.clear();
					const int leafPart = (parts->size() > 1) ? 1 : 0;
					splitTargetParts.push_back(leafPart);
					deformTargetParts.push_back(leafPart);
					splitTargetPart = leafPart;
					deformTargetPart = leafPart;
					MarkSplitDirty();
				}

				ImGui::Separator();
				ImGui::Text("パート数: %d", static_cast<int>(parts->size()));
				ImGui::Text("実行時 Deform LOD: %s  distance %.2f",
					(m_runtimeDistanceLod == 0) ? "Close" : (m_runtimeDistanceLod == 1) ? "Near" : "Far",
					m_runtimeCameraDistance);
				ImGui::Text("有効な分割レベル: %d", GetEffectiveSplitLevel());
				ImGui::Text("元頂点数: %zu", m_lastSourceVertexCount);
				ImGui::Text("生成頂点数: %zu", m_lastBuiltVertexCount);
				ImGui::Text("生成インデックス数: %zu", m_lastBuiltIndexCount);
				if (!useSplitPartSelection && parts->size() > 3 && enableMeshSplit)
				{
					ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f),
						"Split Parts is All. For trees/buildings, select only leaves/water to avoid heavy or broken-looking deformation.");
				}
			}
		}
	}

	void cmp_DeformableModelRenderer::DrawDistanceLodSection()
	{
		if (ImGui::CollapsingHeader("2. 距離 LOD###2. Distance LOD", ImGuiTreeNodeFlags_DefaultOpen))
		{
			bool lod = enableDistanceLod;
			if (ImGui::Checkbox("Deform LODを有効化###Enable Deform LOD", &lod))
			{
				enableDistanceLod = lod;
				MarkSplitDirty();
			}
			ImGui::TextDisabled("近距離では分割と揺れを有効にできます。遠距離では元のメッシュを保ち、揺れを停止して高速化できます。");

			float closeDistance = lodCloseDistance;
			float nearDistance = lodNearDistance;
			if (ImGui::DragFloat("閉じる -> 近い距離###Close -> Near Distance", &closeDistance, 0.25f, 0.0f, 100000.0f, "%.2f"))
			{
				lodCloseDistance = std::max(0.0f, closeDistance);
			}
			if (ImGui::DragFloat("近い -> 遠い距離###Near -> Far Distance", &nearDistance, 0.25f, 0.0f, 100000.0f, "%.2f"))
			{
				lodNearDistance = std::max(0.0f, nearDistance);
			}
			ImGui::DragFloat("LODのヒステリシス###LOD Hysteresis", &lodHysteresis, 0.05f, 0.0f, 1000.0f, "%.2f");

			auto drawLodTier = [&](const char* label, int& split, bool& deform, const char* note)
			{
				ImGui::PushID(label);
				ImGui::SeparatorText(label);
				int level = std::clamp(split, 1, 64);
				if (ImGui::SliderInt("分割レベル###Split Level", &level, 1, 64))
				{
					split = level;
					MarkSplitDirty();
				}
				ImGui::Checkbox("風・波を適用###Apply Wind / Wave", &deform);
				ImGui::TextDisabled("%s", note);
				ImGui::PopID();
			};

			drawLodTier("Close", lodCloseSplitLevel, lodCloseEnableDeform, "Use higher split here. Example: 8-16 for grass, 24-48 for water.");
			drawLodTier("Near", lodNearSplitLevel, lodNearEnableDeform, "Use a lighter split here. Example: 4-8 for grass.");
			drawLodTier("Far", lodFarSplitLevel, lodFarEnableDeform, "Set Split Level to 1 and Apply OFF to stop distant deformation.");

			if (ImGui::Button("プリセット: 閉じる/近いのみ###Preset: Close/Near Only"))
			{
				enableDistanceLod = true;
				lodCloseSplitLevel = std::max(lodCloseSplitLevel, 8);
				lodNearSplitLevel = std::clamp(lodNearSplitLevel, 4, 12);
				lodFarSplitLevel = 1;
				lodCloseEnableDeform = true;
				lodNearEnableDeform = true;
				lodFarEnableDeform = false;
				MarkSplitDirty();
			}
		}
	}

	void cmp_DeformableModelRenderer::DrawMeshSplitSection()
	{
		if (ImGui::CollapsingHeader("3. メッシュ分割###3. Mesh Split", ImGuiTreeNodeFlags_DefaultOpen))
		{
			bool split = enableMeshSplit;
			if (ImGui::Checkbox("Mesh 分割を有効化###Enable Mesh Split", &split))
			{
				enableMeshSplit = split;
				MarkSplitDirty();
			}

			int level = splitLevel;
			if (ImGui::SliderInt("手動分割レベル###Manual Split Level", &level, 1, 64))
			{
				splitLevel = level;
				MarkSplitDirty();
			}
			ImGui::TextDisabled("変形LODが無効の時だけ使用します。草・葉は6～16、水面は24～48が目安です。");

			if (ImGui::Checkbox("スキップ Skinned メッシュ分割###Skip Skinned Mesh Split", &skipSkinnedMeshSplit))
			{
				MarkSplitDirty();
			}
			if (ImGui::Checkbox("Dynamic 分割 Mesh / No Meshlet Buildを使用###Use Dynamic Split Mesh / No Meshlet Build", &useDynamicSplitMesh))
			{
				MarkSplitDirty();
			}
			ImGui::TextDisabled("風・波の変形では有効を推奨します。細分割後の重いMeshlet生成を回避します。");

			if (ImGui::Checkbox("なめらか分割 Normals###Smooth Split Normals", &smoothSplitNormals))
			{
				MarkSplitDirty();
			}
			if (smoothSplitNormals)
			{
				float eps = smoothSplitNormalEpsilon;
				if (ImGui::DragFloat("なめらか Weld Epsilon###Smooth Weld Epsilon", &eps, 0.0001f, 0.000001f, 0.05f, "%.6f"))
				{
					smoothSplitNormalEpsilon = std::clamp(eps, 0.000001f, 0.05f);
					MarkSplitDirty();
				}
			}

			int vertexBudget = std::clamp(maxSplitGeneratedVertices, 3000, 300000);
			if (ImGui::DragInt("生成する頂点数の上限###Max Generated Vertices", &vertexBudget, 1000, 3000, 300000))
			{
				maxSplitGeneratedVertices = std::clamp(vertexBudget, 3000, 300000);
				MarkSplitDirty();
			}
			ImGui::TextDisabled("大きなモデルでは描画パスで巨大なメッシュを再構築せず、自動的に上限を適用します。");

			ImGui::Checkbox("自動ビルド分割メッシュ###Auto Build Split Mesh", &autoBuildSplitMesh);
			ImGui::TextDisabled("無効が最も安全です。無効でも現在のメッシュでシェーダーの風・波は動きます。小さいメッシュでのみ有効にしてください。");
			if (autoBuildSplitMesh)
			{
				ImGui::Checkbox("実行時ビルド分割中更新###Runtime Build Split In Update", &runtimeBuildSplitInUpdate);
				ImGui::TextDisabled("有効時はPlay中のUpdateで分割メッシュを構築・更新し、Drawでは行いません。");
				ImGui::Checkbox("実行時固定分割後 First ビルド###Runtime Lock Split After First Build", &runtimeLockSplitAfterFirstBuild);
				ImGui::TextDisabled("有効時は距離LODの変化だけでは再構築しません。シェーダーの揺れは続きます。");
			}
			else
			{
				runtimeBuildSplitInUpdate = false;
			}

			if (ImGui::Button("分割メッシュを今すぐ再生成###Rebuild Split Mesh Now"))
			{
				MarkSplitDirty();
				EnsureSplitMeshCurrent();
			}
			ImGui::TextDisabled("エディタでメッシュを再構築する操作はここだけです。描画・プレビュー中に自動再構築しません。");
			if (m_editorLastSplitFailed)
			{
				ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "Split mesh rebuild failed. CPU mesh data may be missing or generated vertices exceeded the safety limit.");
			}
			if (m_editorSplitWasClamped)
			{
				ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "Split level was clamped to a safe value for this mesh size.");
			}
		}
	}

	void cmp_DeformableModelRenderer::DrawDeformMotionSection()
	{
		auto data = GetModelDataShared();
		if (ImGui::CollapsingHeader("4. 変形動き###4. Deform Motion", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("シェーダー Deformを有効化###Enable Shader Deform", &enableShaderDeform);
			ImGui::Checkbox("実行時力シェーダー 変形###Runtime Force Shader Deform", &runtimeForceShaderDeform);
			ImGui::TextDisabled("有効時は距離LODで通常停止する範囲でも風・波の揺れを維持します。Drawでの再構築は行いません。");
			ImGui::Checkbox("Advance 中 Entity 更新 Stopped###Advance While Entity Update Stopped", &runtimeAdvanceWhenEntityUpdateStopped);
			ImGui::TextDisabled("有効時はノードがEntity更新を止めても、草・水面のシェーダー用時間は進みます。");
			ImGui::DragFloat("実行時時間拡大率###Runtime Time Scale", &runtimeDeformTimeScale, 0.01f, 0.0f, 16.0f, "%.2fx");
			ImGui::SeparatorText("実行時 GPU Safety");
			ImGui::Checkbox("GPU 安全モード###GPU Safe Mode", &runtimeGpuSafeMode);
			ImGui::TextDisabled("有効時は変形メッシュで停止しやすい処理を避けます。Velocity/DXRを省き、極端な振幅・周波数は描画時だけ制限します。");
			if (runtimeGpuSafeMode)
			{
				ImGui::Checkbox("スキップ Velocity パス###Skip Velocity Pass", &runtimeSkipVelocityPass);
				ImGui::Checkbox("DXR登録を抑制###Suppress DXR Registration", &runtimeSuppressDxrRegistration);
				ImGui::DragFloat("安全最大風 Amplitude###Safe Max Wind Amplitude", &runtimeSafeMaxWindAmplitude, 0.01f, 0.0f, 8.0f, "%.2f");
				ImGui::DragFloat("安全最大波 Amplitude###Safe Max Wave Amplitude", &runtimeSafeMaxWaveAmplitude, 0.01f, 0.0f, 8.0f, "%.2f");
				ImGui::DragFloat("安全最大周波数###Safe Max Frequency", &runtimeSafeMaxFrequency, 0.05f, 0.0001f, 64.0f, "%.2f");
				ImGui::SliderInt("安全最大分割レベル###Safe Max Split Level", &runtimeSafeMaxSplitLevel, 0, 64);
				ImGui::TextDisabled("0は分割上限なし。実行中のフリーズ確認では16以下を推奨します。");
			}
			runtimeForceLodForDeform = std::clamp(runtimeForceLodForDeform, 0, 3);
			const char* forceLodItems[] = { "自動", "近距離", "中距離", "遠距離" };
			ImGui::Combo("力変形 LOD###Force Deform LOD", &runtimeForceLodForDeform, forceLodItems, IM_ARRAYSIZE(forceLodItems));

			const auto deformModes = magic_enum::enum_values<DeformMode>();
			int deformModeIndex = 0;
			std::vector<const char*> deformModeItems;
			deformModeItems.reserve(deformModes.size());
			for (size_t i = 0; i < deformModes.size(); ++i)
			{
				deformModeItems.push_back(GetDeformModeDisplayName(deformModes[i]));
				if (static_cast<int>(deformModes[i]) == deformMode)
				{
					deformModeIndex = static_cast<int>(i);
				}
			}
			if (ImGui::Combo("モード###Mode", &deformModeIndex, deformModeItems.data(), static_cast<int>(deformModeItems.size())))
			{
				deformMode = static_cast<int>(deformModes[static_cast<size_t>(deformModeIndex)]);
			}

			ImGui::DragFloat("振幅###Amplitude", &amplitude, 0.0025f, 0.0f, 10.0f, "%.4f");
			ImGui::DragFloat("周波数###Frequency", &frequency, 0.01f, 0.0f, 100.0f, "%.3f");
			ImGui::DragFloat("速度###Speed", &speed, 0.01f, -20.0f, 20.0f, "%.3f");
			ImGui::DragFloat("Phase オフセット###Phase Offset", &phaseOffset, 0.01f, -1000.0f, 1000.0f, "%.3f");

			float dir[2] = { directionX, directionZ };
			if (ImGui::DragFloat2("風 / 波方向###Wind / Wave Direction", dir, 0.01f, -1.0f, 1.0f, "%.3f"))
			{
				directionX = dir[0];
				directionZ = dir[1];
			}
		}
	}

	void cmp_DeformableModelRenderer::DrawNodeWindSection()
	{
		if (ImGui::CollapsingHeader("5. Program / ノード風###5. Program / Node Wind", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("React へ Program / ノード風###React To Program / Node Wind", &reactToGlobalWind);
			ImGui::DragFloat("全体風 Response###Global Wind Response", &globalWindResponse, 0.01f, 0.0f, 4.0f, "%.2f");
			const GlobalWindState wind = GlobalWind();
			ImGui::Text("実行中の風: 方向 %.2f, %.2f / 強さ %.2f / 残り %.2f秒 / 速度 %.2f",
				wind.directionX,
				wind.directionZ,
				GetGlobalWind01(),
				wind.remainingSeconds,
				wind.speedScale);
			if (ImGui::SmallButton("テスト Gust###Test Gust"))
			{
				RequestGlobalWind(directionX, directionZ, 1.0f, 2.0f, 1.0f);
			}
			ImGui::SameLine();
			if (ImGui::SmallButton("Runtime 風を停止###Stop Runtime Wind"))
			{
				StopGlobalWind();
			}
			ImGui::TextDisabled("NodeGraphの Global Wind Gust で、Wind/Wave/Wind+Wave が同じ風入力に反応します。");
		}
	}

	void cmp_DeformableModelRenderer::DrawWindMaskSection()
	{
		auto data = GetModelDataShared(); const std::vector<ModelData::MeshPart>* parts = data ? &data->GetMeshParts() : nullptr;
		if (ImGui::CollapsingHeader("6. 風ルート / 高さマスク###6. Wind Root / Height Mask", ImGuiTreeNodeFlags_DefaultOpen))
		{
			const char* axisItems[] = { "自動", "X", "Y", "Z" };
			windMaskAxis = std::clamp(windMaskAxis, 0, 3);
			ImGui::Combo("高さ軸###Height Axis", &windMaskAxis, axisItems, IM_ARRAYSIZE(axisItems));

			const char* anchorItems[] = { "自動: ピボットに近い側", "小さい座標側を固定", "大きい座標側を固定" };
			windAnchorMode = std::clamp(windAnchorMode, 0, 2);
			ImGui::Combo("固定ルート横###Fixed Root Side", &windAnchorMode, anchorItems, IM_ARRAYSIZE(anchorItems));

			ImGui::DragFloat("風強度 Multiplier###Wind Strength Multiplier", &windHeightMask, 0.01f, 0.0f, 8.0f, "%.3f");
			ImGui::DragFloat("ルート Stiffness カーブ###Root Stiffness Curve", &windMaskPower, 0.02f, 0.05f, 8.0f, "%.3f");
			ImGui::DragFloat("高さ範囲拡大率###Height Range Scale", &windHeightRangeScale, 0.01f, 0.05f, 10.0f, "%.3f");
			ImGui::DragFloat("Leaf 基本影響###Leaf Base Influence", &windBaseInfluence, 0.01f, 0.0f, 1.0f, "%.3f");
			ImGui::DragFloat("ルート Pin 比率###Root Pin Ratio", &windRootPinRatio, 0.005f, 0.0f, 0.95f, "%.3f");
			ImGui::DragFloat("Vector ブレンド###Vector Blend", &windVectorBlend, 0.01f, 0.0f, 1.0f, "%.3f");
			ImGui::TextDisabled("Leaf Base Influenceで根元側の葉も動かします。Root Pin Ratioでは根元付近だけを固定します。");
			ImGui::TextDisabled("Vector Blendで位置ベクトル方向の揺れを加え、高さ方向のマスクだけに頼らない葉の動きを作ります。");
			ImGui::TextDisabled("Height Range Scaleは固定根元から風マスクが広がる範囲です。1.0=メッシュ全域、0.5=根元寄り、2.0=広く柔らかい揺れです。");
			ImGui::TextDisabled("植物の半分しか動かない場合、Blender系の自然アセットではHeight AxisをZ、Fixed Root SideをMaxにしてください。");

			if (parts)
			{
				float minVals[3] = {
					(std::numeric_limits<float>::max)(),
					(std::numeric_limits<float>::max)(),
					(std::numeric_limits<float>::max)() };
				float maxVals[3] = {
					-(std::numeric_limits<float>::max)(),
					-(std::numeric_limits<float>::max)(),
					-(std::numeric_limits<float>::max)() };
				int selectedPartCount = 0;
				bool anyVertex = false;

				for (size_t partIndex = 0; partIndex < parts->size(); ++partIndex)
				{
					const bool selected = !useDeformPartSelection ||
						PartSelectionContains(deformTargetParts, static_cast<int>(partIndex));
					if (!selected) continue;

					const auto& verts = (*parts)[partIndex].mesh.GetCpuVertices();
					if (verts.empty()) continue;
					++selectedPartCount;

					for (const auto& v : verts)
					{
						const float p[3] = { v.position.x, v.position.y, v.position.z };
						for (int a = 0; a < 3; ++a)
						{
							minVals[a] = (std::min)(minVals[a], p[a]);
							maxVals[a] = (std::max)(maxVals[a], p[a]);
						}
					}
					anyVertex = true;
				}

				if (anyVertex)
				{
					const float extents[3] = {
						(std::max)(0.0f, maxVals[0] - minVals[0]),
						(std::max)(0.0f, maxVals[1] - minVals[1]),
						(std::max)(0.0f, maxVals[2] - minVals[2]) };
					int axis = std::clamp(windMaskAxis, 0, 3) - 1;
					if (axis < 0 || axis > 2)
					{
						axis = 1;
						if (extents[0] > extents[axis]) axis = 0;
						if (extents[2] > extents[axis]) axis = 2;
					}

					const int anchorMode = std::clamp(windAnchorMode, 0, 2);
					float root = minVals[axis];
					if (anchorMode == 2)
					{
						root = maxVals[axis];
					}
					else if (anchorMode == 0)
					{
						root = (std::fabs(minVals[axis]) <= std::fabs(maxVals[axis])) ? minVals[axis] : maxVals[axis];
					}

					const float range = extents[axis] * std::clamp(windHeightRangeScale, 0.05f, 10.0f);
					const float end = (root == maxVals[axis]) ? (root - range) : (root + range);
					const char axisName = axis == 0 ? 'X' : (axis == 1 ? 'Y' : 'Z');
					ImGui::SeparatorText("風範囲プレビュー");
					ImGui::Text("動くパーツ数: %d  Axis: %c  Root: %.3f  Range: %.3f  End: %.3f",
						selectedPartCount, axisName, root, range, end);
					ImGui::Text("基部の影響: %.2f  根元の固定率: %.2f%%  ベクトルブレンド: %.2f",
						std::clamp(windBaseInfluence, 0.0f, 1.0f),
						std::clamp(windRootPinRatio, 0.0f, 0.95f) * 100.0f,
						std::clamp(windVectorBlend, 0.0f, 1.0f));
					ImGui::TextDisabled("選択範囲の境界: X %.3f..%.3f / Y %.3f..%.3f / Z %.3f..%.3f",
						minVals[0], maxVals[0], minVals[1], maxVals[1], minVals[2], maxVals[2]);
				}
				else
				{
					ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.30f, 1.0f),
						"Wind range preview is unavailable. Moving Parts has no CPU vertices or no part is selected.");
				}
			}
		}
	}

	void cmp_DeformableModelRenderer::DrawWaterMaterialSection()
	{
		if (ImGui::CollapsingHeader("7. 水 / 波マテリアル###7. Water / Wave Material"))
		{
			ImGui::DragFloat("波法線強度###Wave Normal Strength", &waveNormalStrength, 0.01f, 0.0f, 1.0f, "%.3f");
			ImGui::TextDisabled("反射に白い筋が出る場合は下げてください。DXR水面では0.08～0.18が安定します。");

			ImGui::Checkbox("水面マテリアルを有効化###Enable Water Material", &enableWaterMaterial);
			ImGui::Checkbox("Real 透明度 Blendを使用###Use Real Alpha Blend", &useAlphaBlendTransparency);
			ImGui::TextDisabled("既定の無効状態では元のマテリアルを保持します。有効時は色味と透過だけ加え、金属度・粗さはモデル／Editor設定を使用します。");
			ImGui::DragFloat("水不透明度###Water Opacity", &waterOpacity, 0.01f, 0.05f, 1.0f, "%.2f");
			ImGui::DragFloat("水 Transmission###Water Transmission", &waterTransmission, 0.01f, 0.0f, 1.0f, "%.2f");
			ImGui::DragFloat("水色調強度###Water Tint Strength", &waterTintStrength, 0.01f, 0.0f, 1.0f, "%.2f");

			ImGui::SeparatorText("太陽きらめき反射");
			ImGui::Checkbox("水面のきらめきを有効化###Enable Water Sparkle", &enableWaterSparkle);
			ImGui::DragFloat("きらめき光量###Sparkle Intensity", &waterSparkleIntensity, 0.05f, 0.0f, 8.0f, "%.2f");
			ImGui::DragFloat("きらめきワールド拡大率###Sparkle World Scale", &waterSparkleWorldScale, 0.25f, 0.1f, 300.0f, "%.2f");
			ImGui::DragFloat("きらめきの鋭さ###Sparkle Sharpness", &waterSparkleSharpness, 1.0f, 4.0f, 512.0f, "%.1f");
			ImGui::DragFloat("最小反射粗さ###Minimum Reflection Roughness", &waterReflectionRoughness, 0.001f, 0.005f, 0.25f, "%.3f");
			ImGui::TextDisabled("光のきらめきはワールド座標を使うため、水面モデルの拡大縮小で模様の大きさは変わりません。");
			ImGui::TextDisabled("遠方の反射光と微細法線は画素範囲でフィルタし、時間方向のちらつきを抑えます。");
			ImGui::TextDisabled("写真のようなきらめきには、Intensity 3.0～5.0、World Scale 35～70、Sharpness 110～220、Roughness Cap 0.015～0.035を推奨します。");
		}
	}

	// ---- Inspector の補助 ----

	void cmp_DeformableModelRenderer::ClampPartIndex(int& value, size_t partCount)
	{
		// -1 は All Parts。範囲外のパート番号は All Parts に戻す。
		if (value >= static_cast<int>(partCount)) value = -1;
		if (value < -1) value = -1;
	}

	bool cmp_DeformableModelRenderer::DrawPartCombo(const ModelData& data, const char* label, int& value)
	{
		const auto& parts = data.GetMeshParts();
		std::string preview = "All Parts";
		if (value >= 0 && value < static_cast<int>(parts.size()))
			preview = GetMeshPartDisplayName(data, static_cast<size_t>(value));

		bool changed = false;
		if (ImGui::BeginCombo(label, preview.c_str()))
		{
			const bool selectedAll = value < 0;
			if (ImGui::Selectable("すべての部位###All Parts", selectedAll))
			{
				value = -1;
				changed = true;
			}
			if (selectedAll) ImGui::SetItemDefaultFocus();

			for (size_t i = 0; i < parts.size(); ++i)
			{
				const std::string item = GetMeshPartDisplayName(data, i);
				const bool selected = value == static_cast<int>(i);
				if (ImGui::Selectable(item.c_str(), selected))
				{
					value = static_cast<int>(i);
					changed = true;
				}
				if (selected) ImGui::SetItemDefaultFocus();
			}
			ImGui::EndCombo();
		}
		return changed;
	}

	void cmp_DeformableModelRenderer::DrawPartSelectionEditor(
		const ModelData& data,
		const char* title,
		const char* help,
		bool& useSelection,
		int& legacyPart,
		std::vector<int>& selectedParts,
		bool rebuildOnChange)
	{
		if (!ImGui::TreeNodeEx(title, ImGuiTreeNodeFlags_DefaultOpen)) return;

		const int partCount = static_cast<int>(data.GetMeshParts().size());
		auto notifyChanged = [&]() { if (rebuildOnChange) MarkSplitDirty(); };

		const char* modeItems[] = { "全パーツ／共通コンボ", "選択したパーツのみ" };
		int mode = useSelection ? 1 : 0;
		if (ImGui::Combo("モード###Mode", &mode, modeItems, IM_ARRAYSIZE(modeItems)))
		{
			useSelection = (mode == 1);
			// 単一指定から複数指定へ切り替えた時は、それまでのパートを最初の選択にする。
			if (useSelection && selectedParts.empty() && legacyPart >= 0)
				selectedParts.push_back(legacyPart);
			SortUniquePartSelection(selectedParts, partCount);
			notifyChanged();
		}

		ImGui::TextDisabled("%s", help);

		if (!useSelection)
		{
			if (DrawPartCombo(data, "Target", legacyPart))
				notifyChanged();
			ImGui::TreePop();
			return;
		}

		SortUniquePartSelection(selectedParts, partCount);
		if (ImGui::Button("すべて###All"))
		{
			selectedParts.clear();
			for (int i = 0; i < partCount; ++i)
				selectedParts.push_back(i);
			notifyChanged();
		}
		ImGui::SameLine();
		if (ImGui::Button("クリア###Clear"))
		{
			selectedParts.clear();
			notifyChanged();
		}
		ImGui::SameLine();
		if (ImGui::Button("反転###Invert"))
		{
			std::vector<int> next;
			for (int i = 0; i < partCount; ++i)
			{
				if (!PartSelectionContains(selectedParts, i))
					next.push_back(i);
			}
			selectedParts = std::move(next);
			notifyChanged();
		}

		ImGui::BeginChild(title, ImVec2(0.0f, std::min(180.0f, 28.0f + static_cast<float>(partCount) * 24.0f)), true);
		for (int i = 0; i < partCount; ++i)
		{
			bool selected = PartSelectionContains(selectedParts, i);
			const std::string label = GetMeshPartDisplayName(data, static_cast<size_t>(i));
			if (ImGui::Checkbox(label.c_str(), &selected))
			{
				if (selected)
					selectedParts.push_back(i);
				else
					selectedParts.erase(std::remove(selectedParts.begin(), selectedParts.end(), i), selectedParts.end());
				SortUniquePartSelection(selectedParts, partCount);
				notifyChanged();
			}
		}
		ImGui::EndChild();
		ImGui::TextDisabled("選択中: %d / %d", static_cast<int>(selectedParts.size()), partCount);
		ImGui::TreePop();
	}

	// ---- プリセット ----

	void cmp_DeformableModelRenderer::DrawPresetButtons(size_t partCount)
	{
		if (ImGui::Button("Nature 風プリセット###Nature Wind Preset"))
			ApplyNatureWindPreset();
		ImGui::SameLine();
		if (ImGui::Button("Leaf のみ Z-上###Leaf Only Z-up"))
			ApplyLeafWindPreset(partCount);
		ImGui::SameLine();
		if (ImGui::Button("水波プリセット###Water Wave Preset"))
			ApplyWaterWavePreset();
	}

	void cmp_DeformableModelRenderer::ApplyPresetCommon()
	{
		// どのプリセットも、分割して Shader で動かし、エンティティ更新が止まっても動きを進める。
		enableMeshSplit = true;
		enableShaderDeform = true;
		runtimeForceShaderDeform = true;
		runtimeAdvanceWhenEntityUpdateStopped = true;
		runtimeDeformTimeScale = 1.0f;
		runtimeForceLodForDeform = 1;
		reactToGlobalWind = true;
		windHeightRangeScale = 1.0f;
	}

	void cmp_DeformableModelRenderer::SetDeformTargetsToAllParts()
	{
		splitTargetPart = -1;
		deformTargetPart = -1;
		useSplitPartSelection = false;
		useDeformPartSelection = false;
		splitTargetParts.clear();
		deformTargetParts.clear();
	}

	void cmp_DeformableModelRenderer::ApplyNatureWindPreset()
	{
		ApplyPresetCommon();
		SetDeformTargetsToAllParts();
		splitLevel = 8;
		enableDistanceLod = true;
		lodCloseSplitLevel = 8;
		lodNearSplitLevel = 4;
		lodFarSplitLevel = 1;
		lodCloseEnableDeform = true;
		lodNearEnableDeform = true;
		lodFarEnableDeform = false;
		deformMode = static_cast<int>(DeformMode::Wind);
		amplitude = 0.045f;
		frequency = 2.20f;
		speed = 1.55f;
		directionX = 1.0f;
		directionZ = 0.18f;
		phaseOffset = 0.0f;
		windHeightMask = 1.0f;
		windMaskAxis = 3;
		windAnchorMode = 2;
		windMaskPower = 1.45f;
		windBaseInfluence = 0.22f;
		windRootPinRatio = 0.025f;
		windVectorBlend = 0.40f;
		globalWindResponse = 1.0f;
		enableWaterMaterial = false;
		enableWaterSparkle = false;
		MarkSplitDirty();
	}

	void cmp_DeformableModelRenderer::ApplyLeafWindPreset(size_t partCount)
	{
		ApplyPresetCommon();
		splitLevel = 8;
		// 2パート以上のモデルは、1番を葉として扱う (幹は動かさない)。
		const int leafPart = (partCount > 1) ? 1 : -1;
		splitTargetPart = leafPart;
		deformTargetPart = leafPart;
		useSplitPartSelection = (leafPart >= 0);
		useDeformPartSelection = (leafPart >= 0);
		splitTargetParts.clear();
		deformTargetParts.clear();
		if (leafPart >= 0)
		{
			splitTargetParts.push_back(leafPart);
			deformTargetParts.push_back(leafPart);
		}
		deformMode = static_cast<int>(DeformMode::Wind);
		amplitude = 0.038f;
		frequency = 2.65f;
		speed = 1.85f;
		directionX = 1.0f;
		directionZ = 0.22f;
		windHeightMask = 1.0f;
		windMaskAxis = 3;       // Z
		windAnchorMode = 2;     // max Z side fixed. Blender foliage in the supplied Nature assets uses this shape.
		windMaskPower = 1.55f;
		windBaseInfluence = 0.28f;
		windRootPinRatio = 0.015f;
		windVectorBlend = 0.50f;
		globalWindResponse = 1.0f;
		enableWaterMaterial = false;
		enableWaterSparkle = false;
		MarkSplitDirty();
	}

	void cmp_DeformableModelRenderer::ApplyWaterWavePreset()
	{
		ApplyPresetCommon();
		SetDeformTargetsToAllParts();
		splitLevel = 48;
		deformMode = static_cast<int>(DeformMode::Wave);
		amplitude = 0.070f;
		frequency = 2.85f;
		speed = 1.08f;
		directionX = 1.0f;
		directionZ = 0.32f;
		phaseOffset = 0.0f;
		waveNormalStrength = 0.48f;
		globalWindResponse = 0.75f;
		windBaseInfluence = 0.0f;
		windRootPinRatio = 0.0f;
		windVectorBlend = 0.0f;
		enableWaterMaterial = true;
		useAlphaBlendTransparency = false;
		waterOpacity = 0.70f;
		waterTransmission = 0.66f;
		waterTintStrength = 0.58f;
		enableWaterSparkle = true;
		waterSparkleIntensity = 1.35f;
		waterSparkleWorldScale = 24.0f;
		waterSparkleSharpness = 48.0f;
		waterReflectionRoughness = 0.075f;
		MarkSplitDirty();
	}

	void cmp_DeformableModelRenderer::DrawBaseRendererSection()
	{
		if (ImGui::CollapsingHeader("基本 ModelRenderer 設定###Base ModelRenderer Settings"))
		{
			cmp_ModelRenderer::ExposeToEditor();
		}
	}
}
