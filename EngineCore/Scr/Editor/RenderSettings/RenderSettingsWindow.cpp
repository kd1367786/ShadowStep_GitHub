#include "Editor/RenderSettings/RenderSettingsWindow.h"
#include "Framework/Graphics/Renderer/FrameRenderer.h"
#include "Framework/Runtime/RuntimeDisplaySettings.h"
#include "Framework/Platform/Win32FileDialog.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Runtime/RuntimePlainFogSettings.h"
#include "Framework/Core/JobSystem.h"
#include "Framework/Shader/ShaderHotReload/ShaderHotReload.h"
#include "Framework/Debug/CpuScopeProfiler.h"

namespace
{

	std::filesystem::path GetExeDirectoryForMeshDiag()
	{
		wchar_t exePath[MAX_PATH]{};
		const DWORD length = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
		if (length == 0 || length >= MAX_PATH)
		{
			return std::filesystem::current_path();
		}
		return std::filesystem::path(exePath).parent_path();
	}

	struct D3D12CoreCopyStateForMeshDiag
	{
		bool exists = false;
		std::string path;
	};

	const D3D12CoreCopyStateForMeshDiag& GetD3D12CoreCopyStateForMeshDiag()
	{
		// Agility SDK の配置はプロセス実行中に変わらない。
		// 診断 UI を開いたままでも毎フレーム filesystem::exists を発行しない。
		static const D3D12CoreCopyStateForMeshDiag state = []()
		{
			D3D12CoreCopyStateForMeshDiag value{};
			std::error_code ec;
			const std::filesystem::path expected = GetExeDirectoryForMeshDiag() / L"D3D12" / L"D3D12Core.dll";
			value.exists = std::filesystem::exists(expected, ec);
			value.path = Win32PathUtils::WideToUtf8Path(expected.wstring());
			if (!value.exists)
			{
				value.path += "  (missing)";
			}
			return value;
		}();
		return state;
	}
}

void RenderSettingsWindow::DrawWindowSettingsUi(FrameRenderer& renderer, const Host& host)
{
	if (!ImGui::CollapsingHeader("ウィンドウ・解像度###Window / Resolution", ImGuiTreeNodeFlags_DefaultOpen))
		return;

	ImGui::Text("現在: %u x %u / %s", host.width, host.height, host.windowFullScreen ? "Borderless Fullscreen" : "Fixed Window");
	ImGui::TextDisabled("マウスによるサイズ変更は無効です。安全に変更するには下のボタンを使ってください。");
	if (host.pendingWindowSizeChange)
	{
		ImGui::Text("変更予定: %u x %u / %s", host.pendingWindowWidth, host.pendingWindowHeight, host.pendingWindowFullScreen ? "Fullscreen" : "Windowed");
	}

	if (ImGui::Button("フルスクリーン###Fullscreen"))
	{
		RuntimeDisplaySettings::RequestWindowSize(0, 0, true);
	}
	ImGui::SameLine();
	if (ImGui::Button("ウィンドウ 1280×640###Window 1280 x 640"))
	{
		RuntimeDisplaySettings::RequestWindowSize(1280, 640, false);
	}
	ImGui::SameLine();
	if (ImGui::Button("ウィンドウ 1280×720###Window 1280 x 720"))
	{
		RuntimeDisplaySettings::RequestWindowSize(1280, 720, false);
	}

	if (ImGui::Button("ウィンドウ 1600×900###Window 1600 x 900"))
	{
		RuntimeDisplaySettings::RequestWindowSize(1600, 900, false);
	}

	static int customSize[2] = { 1280, 640 };
	ImGui::InputInt2("カスタムクライアント領域サイズ###Custom client size", customSize);
	customSize[0] = std::clamp(customSize[0], 320, 1600);
	customSize[1] = std::clamp(customSize[1], 240, 900);
	ImGui::TextDisabled("ウィンドウ表示の指定サイズは1600×900までです。それ以上はフルスクリーンを使用してください。");
	if (ImGui::Button("カスタムウィンドウサイズを適用###Apply Custom Window Size"))
	{
		RuntimeDisplaySettings::RequestWindowSize(static_cast<uint32_t>(customSize[0]), static_cast<uint32_t>(customSize[1]), false);
	}

	ImGui::Separator();
}

namespace
{
	// ラベル配列から選ぶ Combo。範囲外の値は端へ寄せて表示する。変更されたら true。
	template <size_t N>
	bool ComboByIndex(const char* label, int& index, const char* const (&labels)[N])
	{
		index = std::clamp(index, 0, static_cast<int>(N) - 1);
		return ImGui::Combo(label, &index, labels, static_cast<int>(N));
	}

	const char* OnOff(bool value) { return value ? "on" : "off"; }
	const char* YesNo(bool value) { return value ? "yes" : "no"; }

	// ---- Mesh Shader 診断 (StandardShader の公開情報だけを見る) ----

	void DrawMeshShaderToggles(StandardShader& standard)
	{
		bool meshEnabled = standard.IsMeshShaderEnabled();
		if (ImGui::Checkbox("静的メッシュシェーダーパスを有効化###Enable Static Mesh Shader Paths", &meshEnabled))
		{
			standard.SetMeshShaderEnabled(meshEnabled);
			standard.ForceMeshShaderLogNextFrame();
		}
		bool meshLogEnabled = standard.IsMeshShaderLogEnabled();
		if (ImGui::Checkbox("メッシュシェーダーのログをVisual Studioへ出力###Output Mesh Shader Log to Visual Studio", &meshLogEnabled))
		{
			standard.SetMeshShaderLogEnabled(meshLogEnabled);
			standard.ForceMeshShaderLogNextFrame();
		}
		ImGui::SameLine();
		if (ImGui::Button("今すぐログを出力###Log Now"))
		{
			standard.ForceMeshShaderLogNextFrame();
		}
	}

	void DrawMeshShaderRuntimeDiagnostics(const StandardShader& standard)
	{
		const D3D12CoreCopyStateForMeshDiag& d3d12CoreState = GetD3D12CoreCopyStateForMeshDiag();

		ImGui::Separator();
		ImGui::TextUnformatted("メッシュシェーダー実行時診断");
		ImGui::Text("メッシュシェーダーAPI対応（ENGINECORE_HAS_MESH_SHADER_API）: %s", standard.WasBuiltWithMeshShaderApi() ? "1" : "0");
		ImGui::Text("EngineCore Agility SDK ビルド版: %d", standard.GetMeshShaderBuildAgilitySdkVersion());
		ImGui::Text("DXCヘッダー: %s", YesNo(standard.WasBuiltWithDxcApi()));
		ImGui::Text("DXC検出: %s", YesNo(standard.IsMeshShaderDxcFound()));
		ImGui::TextWrapped("dxcompiler.dll のパス: %s", standard.GetMeshShaderDxcPath().empty() ? "not found" : standard.GetMeshShaderDxcPath().c_str());
		ImGui::Text("D3D12 Agility SDK有効: %s （設定=%d、公開SDKVersion=%d）",
			YesNo(PROJECT1_USE_D3D12_AGILITY_SDK != 0),
			PROJECT1_USE_D3D12_AGILITY_SDK,
			(PROJECT1_USE_D3D12_AGILITY_SDK != 0) ? 619 : 0);
		ImGui::Text("D3D12Core.dll コピー済み: %s", YesNo(d3d12CoreState.exists));
		ImGui::TextWrapped("D3D12Core.dll のパス: %s", d3d12CoreState.path.c_str());
		ImGui::Text("MeshShaderTier: %s (%d)", standard.GetMeshShaderTierName().c_str(), standard.GetMeshShaderTierValue());
		ImGui::Text("ID3D12GraphicsCommandList6 利用可: %s", YesNo(standard.IsMeshShaderCommandList6AvailableLastFrame()));
		ImGui::Text("Lit用Mesh PSO準備完了: %s", YesNo(standard.IsLitMeshPsoReady()));
		ImGui::Text("Shadow用Mesh PSO準備完了: %s", YesNo(standard.IsShadowMeshPsoReady()));
		ImGui::TextDisabled("  Shadow詳細: 深度のみ=%s αクリップ=%s",
			YesNo(standard.IsShadowMeshDepthOnlyPsoReady()),
			YesNo(standard.IsShadowMeshAlphaClipPsoReady()));
		ImGui::Text("ContactDepth用Mesh PSO準備完了: %s", YesNo(standard.IsContactDepthMeshPsoReady()));
		ImGui::TextDisabled("  ContactDepth詳細: 深度のみ=%s αクリップ=%s",
			YesNo(standard.IsShadowMeshSceneDepthOnlyPsoReady()),
			YesNo(standard.IsShadowMeshSceneDepthAlphaClipPsoReady()));
		ImGui::Text("Velocity用Mesh PSO準備完了: %s", YesNo(standard.IsVelocityMeshPsoReady()));
		ImGui::Text("Unlit用Mesh PSO準備完了: %s", YesNo(standard.IsUnlitMeshPsoReady()));
		ImGui::Text("Cartoon用Mesh PSO準備完了: %s", YesNo(standard.IsCartoonMeshPsoReady()));
		ImGui::Text("BrightMask用Mesh PSO準備完了: %s", YesNo(standard.IsBrightMaskMeshPsoReady()));
		if (PROJECT1_USE_D3D12_AGILITY_SDK == 0)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.20f, 1.0f),
				"PROJECT1_USE_D3D12_AGILITY_SDK is 0. The app may be using the OS D3D12 runtime even if D3D12Core.dll was copied.");
		}
		if (!d3d12CoreState.exists)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.42f, 1.0f),
				"D3D12Core.dll is missing next to the exe. Rebuild EngineCore or copy Microsoft.Direct3D.D3D12 runtime to .\\D3D12\\.");
		}
	}

	void DrawMeshShaderFrameStats(const StandardShader& standard)
	{
		ImGui::Separator();
		ImGui::Text("準備完了: %s / 前フレーム使用: %s", YesNo(standard.IsMeshShaderReady()), YesNo(standard.IsMeshShaderUsedLastFrame()));
		ImGui::Text("候補バッチ: %u / 使用可能: %u / DispatchMesh: %u / インデックス描画へ切替: %u",
			standard.GetMeshShaderCandidateBatchesLastFrame(),
			standard.GetMeshShaderEligibleBatchesLastFrame(),
			standard.GetMeshShaderDispatchesLastFrame(),
			standard.GetMeshShaderFallbackBatchesLastFrame());
		ImGui::Text("Meshletグループ: %llu / インスタンス: %llu / 送信三角形: %llu",
			static_cast<unsigned long long>(standard.GetMeshShaderDispatchedMeshletGroupsLastFrame()),
			static_cast<unsigned long long>(standard.GetMeshShaderDispatchedInstancesLastFrame()),
			static_cast<unsigned long long>(standard.GetMeshShaderSubmittedTrianglesLastFrame()));

		ImGui::Separator();
		ImGui::TextUnformatted("メッシュシェーダー・パス統計");
		constexpr StandardShader::MeshShaderPass kPasses[] =
		{
			StandardShader::MeshShaderPass::Lit,
			StandardShader::MeshShaderPass::Shadow,
			StandardShader::MeshShaderPass::ContactDepth,
			StandardShader::MeshShaderPass::Velocity,
			StandardShader::MeshShaderPass::Unlit,
			StandardShader::MeshShaderPass::Cartoon,
			StandardShader::MeshShaderPass::BrightMask,
		};
		for (const StandardShader::MeshShaderPass pass : kPasses)
		{
			const auto& stats = standard.GetMeshShaderPassStats(pass);
			ImGui::Text("%s:", StandardShader::GetMeshShaderPassName(pass));
			ImGui::Indent();
			ImGui::Text("候補: %u", stats.candidateBatches);
			ImGui::Text("使用可能: %u", stats.eligibleBatches);
			ImGui::Text("DispatchMesh発行数: %u", stats.dispatches);
			ImGui::Text("フォールバック: %u", stats.fallbackBatches);
			ImGui::TextWrapped("最後のフォールバック理由: %s", stats.lastFallbackReason.c_str());
			ImGui::TextDisabled("Meshletグループ=%llu / インスタンス=%llu / 三角形=%llu",
				static_cast<unsigned long long>(stats.meshletGroups),
				static_cast<unsigned long long>(stats.instances),
				static_cast<unsigned long long>(stats.triangles));
			ImGui::Unindent();
		}
	}

	void DrawShadowVelocityDiagnostics(const StandardShader& standard)
	{
		ImGui::Separator();
		ImGui::TextUnformatted("ShadowとVelocityの整合性診断");
		const auto& shadowDiag = standard.GetShadowMeshShaderDiagnostics();
		ImGui::Text("Shadowカリング視錐台: %s", shadowDiag.usesLightFrustumCulling ? "light cascade frustum" : "not confirmed");
		ImGui::Text("Shadowカスケード行列更新: %s", YesNo(shadowDiag.cascadeMatricesUpdated));
		ImGui::TextWrapped("Shadowの状態: %s", shadowDiag.lastStatus.c_str());
		for (int cascade = 0; cascade < kCascadeCount; ++cascade)
		{
			ImGui::TextDisabled("カスケード%d: 分割=%.2f テクセル=%.4f インスタンス=%u Meshlet=%llu 三角形=%llu",
				cascade,
				shadowDiag.cascadeSplits[cascade],
				shadowDiag.cascadeTexelSize[cascade],
				shadowDiag.cascadeDrawCount[cascade],
				static_cast<unsigned long long>(shadowDiag.cascadeMeshletGroups[cascade]),
				static_cast<unsigned long long>(shadowDiag.cascadeTriangles[cascade]));
		}

		const auto& velocityDiag = standard.GetVelocityMeshShaderDiagnostics();
		ImGui::Text("Velocity前フレームVP行列: %s / 描画サイズ: %s / ジッター: %s",
			YesNo(velocityDiag.hasPrevViewProj),
			velocityDiag.renderSizeValid ? "valid" : "invalid",
			velocityDiag.jitterValid ? "valid" : "invalid");
		ImGui::Text("Velocityインスタンス: 候補=%u / 前回行列なし・同一=%u / MeshDispatch=%u / 従来描画=%u",
			velocityDiag.candidateInstances,
			velocityDiag.missingPrevWorldInstances,
			velocityDiag.meshShaderDispatches,
			velocityDiag.indexedFallbacks);
		ImGui::TextWrapped("Velocityの状態: %s", velocityDiag.lastStatus.c_str());
		ImGui::TextDisabled("FSR/TAAの履歴が不安定な場合は、VelocityのMeshDispatchと従来描画の件数を比較してください。静止物体の同一prevWorldは正常ですが、移動体では確認が必要です。");
	}

	void DrawMeshletLodDiagnostics(const StandardShader& standard)
	{
		ImGui::Separator();
		ImGui::TextUnformatted("Meshlet階層LOD診断");
		const auto& lodStats = standard.GetMeshShaderLodStats();
		ImGui::Text("選択Meshlet LOD: LOD%u", lodStats.selectedLod);
		ImGui::Text("LOD強制モード: %s", lodStats.forcedMode == 0xffffffffu ? "Auto" : "Forced");
		ImGui::Text("Shadow LODバイアス: %.2f", lodStats.shadowLodBias);
		ImGui::Text("Meshlet LOD切替距離: %.1f / %.1f / %.1f",
			lodStats.switchDistance[0], lodStats.switchDistance[1], lodStats.switchDistance[2]);
		ImGui::Text("Meshlet LOD遷移・ヒステリシス: %.2f", lodStats.transitionHysteresis);
		for (int lod = 0; lod < 3; ++lod)
		{
			ImGui::TextDisabled("LOD%d: 描画=%u / Meshlet=%llu / 三角形=%llu",
				lod,
				lodStats.lodDrawCount[lod],
				static_cast<unsigned long long>(lodStats.meshletGroupsPerLod[lod]),
				static_cast<unsigned long long>(lodStats.trianglesPerLod[lod]));
		}
		ImGui::TextWrapped("Meshlet LOD選択メモ: %s", lodStats.lastSelection.c_str());
		ImGui::TextDisabled("cmp_ModelRendererのMeshlet階層LODを有効にするとLOD1/LOD2が計上されます。モデルファイル数ではなく、メッシュ内のMeshlet範囲ごとの件数です。");
	}

	// Mesh Shader を使うバッチの選び方 (小さすぎるバッチは従来描画の方が速い)。
	void DrawMeshShaderSelectionPolicy(StandardShader& standard)
	{
		MeshShaderSelectionSettings meshPolicy = standard.GetMeshShaderSelectionSettings();
		int minGroups = static_cast<int>(meshPolicy.minMeshletGroups);
		int minTriangles = static_cast<int>(meshPolicy.minSubmittedTriangles);
		int minMediumInstances = static_cast<int>(meshPolicy.minInstancesForMediumMesh);
		int mediumTriangleThreshold = static_cast<int>(meshPolicy.mediumMeshTriangleThreshold);
		bool meshPolicyChanged = false;
		meshPolicyChanged |= ImGui::SliderInt("最小メッシュレットグループ数###Min meshlet groups", &minGroups, 1, 512);
		meshPolicyChanged |= ImGui::SliderInt("最小送信三角形数###Min submitted triangles", &minTriangles, 0, 65536);
		meshPolicyChanged |= ImGui::SliderInt("中規模メッシュの最小インスタンス数###Min instances for medium mesh", &minMediumInstances, 1, 32);
		meshPolicyChanged |= ImGui::SliderInt("中規模メッシュの三角形数しきい値###Medium mesh triangle threshold", &mediumTriangleThreshold, 0, 32768);
		if (meshPolicyChanged)
		{
			meshPolicy.minMeshletGroups = static_cast<uint32_t>((std::max)(minGroups, 1));
			meshPolicy.minSubmittedTriangles = static_cast<uint32_t>((std::max)(minTriangles, 0));
			meshPolicy.minInstancesForMediumMesh = static_cast<uint32_t>((std::max)(minMediumInstances, 1));
			meshPolicy.mediumMeshTriangleThreshold = static_cast<uint32_t>((std::max)(mediumTriangleThreshold, 0));
			standard.SetMeshShaderSelectionSettings(meshPolicy);
			standard.ForceMeshShaderLogNextFrame();
		}
		if (ImGui::Button("メッシュシェーダー安全設定###Mesh Shader Safe Defaults"))
		{
			standard.SetMeshShaderSelectionSettings(MeshShaderSelectionSettings{});
			standard.ForceMeshShaderLogNextFrame();
		}
		ImGui::SameLine();
		if (ImGui::Button("メッシュシェーダー積極的テスト###Mesh Shader Aggressive Test"))
		{
			MeshShaderSelectionSettings aggressive{};
			aggressive.minMeshletGroups = 48;
			aggressive.minSubmittedTriangles = 4096;
			aggressive.minInstancesForMediumMesh = 2;
			aggressive.mediumMeshTriangleThreshold = 2048;
			standard.SetMeshShaderSelectionSettings(aggressive);
			standard.ForceMeshShaderLogNextFrame();
		}
		ImGui::TextWrapped("最後のフォールバック理由: %s", standard.GetMeshShaderLastFallbackReason().c_str());
		const std::string meshShaderDiagnostics = standard.GetMeshShaderDiagnostics();
		ImGui::TextWrapped("状態:\n%s", meshShaderDiagnostics.c_str());
		ImGui::TextWrapped("最後のログ: %s", standard.GetMeshShaderLastFrameLog().c_str());
		ImGui::TextDisabled("GPU MeshletカリングはCPU生成の視錐台平面とHLSLの球判定を使用します。階層LODは有効ですがCone/HZBは未対応です。");
		ImGui::TextDisabled("Lit・Unlit・Cartoon・Shadow・ContactDepth・BrightMask・VelocityのバッチはMeshletを使用できます。スキニングはボーンパレットを指定したMesh Shader内で実施します。");
		ImGui::TextDisabled("アニメーションが欠けないよう、スキニングMeshletの視錐台カリングは控えめにしています。Trail・小型・動的メッシュは従来のインデックス描画へ切り替えます。");
	}
}

void RenderSettingsWindow::DrawRenderTechnologyWindow(FrameRenderer& renderer, const Host& host)
{
	renderer.ClampRenderTechnologySettings();

	// HDRIのGPUリソース変更は、Application::Execute()内の安全なフレーム境界で適用する。
	// このImGuiウィンドウを描画している最中には行わない。
	ImGui::Begin("描画技術###Render Technologies / Dounyu Gijutsu");
	const double rawFrameMs = FpsCounter::Instance().GetRawDeltaSeconds() * 1000.0;
	const double simFrameMs = FpsCounter::Instance().GetDeltaSeconds() * 1000.0;
	ImGui::Text("フレーム: 実測%.2f ms / 固定dt %.2f ms / 平滑FPS %.1f", rawFrameMs, simFrameMs, FpsCounter::Instance().GetSmoothFps());

	DrawFramePacingControls(host);
	DrawCpuFrameProfilerSection(renderer, host);

	const std::string gpuSummary = Dx12Device::Instance().GetGpuProfiler().GetLastResultsSummary();
	if (!gpuSummary.empty())
	{
		ImGui::TextWrapped("GPU: %s", gpuSummary.c_str());
	}
	ImGui::Text("描画サイズ: %u×%u → 出力サイズ: %u×%u", renderer.m_internalWidth, renderer.m_internalHeight, host.width, host.height);

	DrawQualityPresetControls(renderer);
	DrawWindowSettingsUi(renderer, host);
	ImGui::Text("DXR: %s / SSR: 無効 / SSGI: %s / GTAO: %s / Fog: %s",
		DxrReflection::InstanceRef().IsReady() ? "Ready" : "Not Ready",
		renderer.m_ssgi.IsReady() ? "Ready" : "Not Ready",
		renderer.m_gtao.IsReady() ? "Ready" : "Not Ready",
		renderer.m_volumetricFog.IsReady() ? "Ready" : "Not Ready");
	ImGui::Text("反射のデバッグ表示: SSRは無効です。DXRの反射合成のみを使用します。");

	DrawMeshShaderSection(renderer);
	DrawDebugPresetButtons(renderer);

	DrawColorGradingSection(renderer, host);
	DrawShadowSection(renderer, host);
	renderer.ApplyShadowSettingsToStandardShader();
	DrawDxrReflectionSection(renderer, host);
	DrawSsgiSection(renderer, host);
	DrawGtaoSection(renderer, host);
	DrawShadowQuerySection(renderer, host);
	DrawGroundIndicatorSection(renderer, host);
	DrawPlainFogSection(renderer, host);
	DrawVolumetricFogSection(renderer, host);
	DrawTemporalSection(renderer, host);
	DrawFsr3Section(renderer, host);
	DrawJobSystemSection(renderer, host);
	DrawShaderHotReloadSection();

	renderer.ClampRenderTechnologySettings();
	ImGui::End();
}

void RenderSettingsWindow::DrawFramePacingControls(const Host& host)
{
	static const char* const kFramePacingLabels[] =
	{
		"無制限: 制限なし",
		"固定30fps: FrameLimiter",
		"固定60fps: FrameLimiter",
		"固定120fps: FrameLimiter",
		"固定144fps: FrameLimiter",
		"VSync: Present待機",
		"低遅延: DXGI待機"
	};
	int pacingIndex = static_cast<int>(*host.framePacingMode);
	if (ComboByIndex("Frame pacing policy", pacingIndex, kFramePacingLabels))
	{
		*host.framePacingMode = static_cast<FramePacingMode>(pacingIndex);
	}

	static const char* const kLatencyPresetLabels[] =
	{
		"低遅延: 最大フレーム遅延1",
		"バランス: 最大フレーム遅延2",
		"速度優先: 最大フレーム遅延3"
	};
	int latencyPresetIndex = static_cast<int>(*host.dxgiFrameLatencyPreset);
	if (ComboByIndex("DXGI latency preset", latencyPresetIndex, kLatencyPresetLabels))
	{
		*host.dxgiFrameLatencyPreset = static_cast<DxgiFrameLatencyPreset>(latencyPresetIndex);
	}

	const auto& dev = Dx12Device::Instance();
	ImGui::TextDisabled("有効状態: VSync=%s / DXGI待機=%s / DXGI遅延=%u / Tearing=%s",
		OnOff(dev.IsVSyncEnabled()),
		OnOff(dev.IsFrameLatencyWaitEnabled()),
		dev.GetMaximumFrameLatency(),
		dev.IsAllowTearingSupported() ? "available" : "off");
	ImGui::TextDisabled("競合スケジューリング: GPUキュー=%s / D3D12検証=%s",
		dev.IsHighPriorityCommandQueueEnabled() ? "HIGH" : "NORMAL",
		dev.IsDebugLayerEnabled() ? "ON" : "OFF (runtime optimized)");

	switch (*host.framePacingMode)
	{
	case FramePacingMode::LowLatency:
		ImGui::TextDisabled("低遅延: FrameLimiter無効、DXGI待機有効、最大遅延1、VSync無効。");
		break;
	case FramePacingMode::VSync:
		ImGui::TextDisabled("VSync優先: FrameLimiterとDXGI待機を無効にし、最大遅延2。Present/VSyncでフレーム間隔を調整します。");
		break;
	case FramePacingMode::Unlimited:
		ImGui::TextDisabled("無制限: FrameLimiterとDXGI待機を無効にし、FPSの実際の上限を確認します。");
		break;
	default:
		ImGui::TextDisabled("固定FPS: FrameLimiter有効、DXGI待機とVSync無効。最初はBalanced・最大遅延2を推奨します。");
		break;
	}
}

void RenderSettingsWindow::DrawQualityPresetControls(FrameRenderer& renderer)
{
	static const char* const kQualityLabels[] =
	{
		"低: 最も軽量",
		"中: 安定動作向け",
		"高: 効果と負荷の両立",
		"最高: 最大品質",
		"カスタム: 手動設定"
	};
	int qualityIndex = static_cast<int>(renderer.m_renderQualityPreset);
	if (ComboByIndex("Render quality preset", qualityIndex, kQualityLabels))
	{
		renderer.ApplyRenderQualityPreset(static_cast<RenderQualityPreset>(qualityIndex));
	}
	ImGui::SameLine();
	if (ImGui::Button("中規模メッシュの安定設定を適用###Apply Medium Stability"))
	{
		renderer.ApplyRenderQualityPreset(RenderQualityPreset::Medium);
	}
	ImGui::TextDisabled("中品質ではSSGI/Fog/DXRを無効にしてGTAOと描画倍率0.75を維持します。高品質では効果を保ちつつステップ数とDXR対象数を抑えます。");
}

void RenderSettingsWindow::DrawMeshShaderSection(FrameRenderer& renderer)
{
	if (!ImGui::CollapsingHeader("メッシュシェーダー・静的メッシュレット###Mesh Shader / Static Meshlet", ImGuiTreeNodeFlags_DefaultOpen)) return;

	auto& standard = ShaderManager::Instance().Standard();
	DrawMeshShaderToggles(standard);
	DrawHzbControls(renderer);
	DrawMeshShaderRuntimeDiagnostics(standard);
	DrawMeshShaderFrameStats(standard);
	DrawShadowVelocityDiagnostics(standard);
	DrawMeshletLodDiagnostics(standard);
	DrawMeshShaderSelectionPolicy(standard);
}

void RenderSettingsWindow::DrawHzbControls(FrameRenderer& renderer)
{
	ImGui::Separator();
	ImGui::TextUnformatted("HZB遮蔽カリング（Meshlet）");
	ImGui::Checkbox("HZBオクルージョンカリングを有効化###Enable HZB Occlusion Culling", &renderer.m_hzbOcclusionEnabled);
	ImGui::SetItemTooltip(
		"前フレームのシーン深度から Hi-Z を作り、完全に隠れている Meshlet を落とす。\n"
		"Mesh Shader パスにのみ効く。1 フレーム遅れのため、カメラカット直後は自動で無効になる。");

	int hzbDivisor = static_cast<int>(renderer.m_hzbResolutionDivisor);
	if (ImGui::SliderInt("HZB解像度の除数###HZB Resolution Divisor", &hzbDivisor, 1, 8))
	{
		renderer.m_hzbResolutionDivisor = static_cast<uint32_t>(std::clamp(hzbDivisor, 1, 8));
	}
	ImGui::SetItemTooltip("内部解像度に対する縮小率。小さいほど精度が上がるが構築コストも上がる。既定は 4。");

	ImGui::SliderFloat("HZB保守的スケール###HZB Conservative Scale", &renderer.m_hzbConservativeScale, 1.0f, 2.0f, "%.2f");
	ImGui::SetItemTooltip(
		"判定に使う Meshlet 境界球の半径倍率。\n"
		"上げるほど落とす数は減るが、1 フレーム遅れによる欠けが起きにくくなる。");

	ImGui::Text("このフレームで有効: %s", YesNo(renderer.m_hzbCullingActiveThisFrame));
	if (renderer.m_hzbOcclusion.IsReady())
	{
		ImGui::Text("HZB: %u×%u（%u Mip、元の%u分の1 / %u×%u）",
			renderer.m_hzbOcclusion.GetWidth(), renderer.m_hzbOcclusion.GetHeight(),
			renderer.m_hzbOcclusion.GetMipCount(), renderer.m_hzbOcclusion.GetResolutionDivisor(),
			renderer.m_hzbOcclusion.GetSourceWidth(), renderer.m_hzbOcclusion.GetSourceHeight());
	}
	else
	{
		ImGui::TextUnformatted("HZB: 未初期化");
	}
}

// 見た目の確認用プリセットとデバッグ表示の切り替え。
void RenderSettingsWindow::DrawDebugPresetButtons(FrameRenderer& renderer)
{
	if (ImGui::Button("クリーンプリセット###Clean Preset"))
	{
		renderer.m_renderQualityPreset = RenderQualityPreset::Custom;
		renderer.ApplyRenderTechnologyCleanPreset();
	}
	ImGui::SameLine();
	if (ImGui::Button("強い効果のプリセット###Strong Preset"))
	{
		renderer.m_renderQualityPreset = RenderQualityPreset::Custom;
		renderer.ApplyRenderTechnologyStrongCheckPreset();
	}
	ImGui::SameLine();
	if (ImGui::Button("SSGI表示確認###SSGI Visual Check"))
	{
		renderer.m_ssgiSettings.enable = true;
		renderer.m_ssgiSettings.intensity = std::max(renderer.m_ssgiSettings.intensity, 0.85f);
		renderer.m_ssgiDebugMode = 3;
	}
	ImGui::SameLine();
	if (ImGui::Button("DXRヒット判定###DXR Hit Check"))
	{
		renderer.m_dxrReflectionSettings.enable = true;
		renderer.m_dxrReflectionSettings.debugMode = 1;
		renderer.m_ssrSettings.enable = false;
		renderer.m_enableSSRTemporal = false;
	}
	ImGui::SameLine();
	if (ImGui::Button("デバッグを無効化###Debug Off"))
	{
		renderer.m_ssgiDebugMode = 0;
		renderer.m_gtaoDebugMode = 0;
		renderer.m_fogDebugMode = 0;
		renderer.m_ssrSettings.debugMode = 0;
		renderer.m_dxrReflectionSettings.debugMode = 0;
	}
}

void RenderSettingsWindow::DrawCpuFrameProfilerSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("CPUフレーム待機の計測###CPU Frame Wait Profiler", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const auto& p = (*host.lastCpuFrameProfile);
		const double waitTotal = p.limiterWaitMs + p.dxgiFrameLatencyWaitMs + p.fenceWaitMs + p.presentMs;
		ImGui::Text("フレーム実測 %.2f ms / GPU合計 %.2f ms / CPU待機合計 %.2f ms", p.frameRawMs, p.gpuTotalMs, waitTotal);
		ImGui::Text("Limiter待機 %.2f / DXGI待機 %.2f / Fence待機 %.2f / Present %.2f ms",
			p.limiterWaitMs, p.dxgiFrameLatencyWaitMs, p.fenceWaitMs, p.presentMs);
		ImGui::Text("フレーム開始 %.2f / Scene更新 %.2f / 物理更新 %.2f / Scene描画 %.2f ms",
			p.beginFrameMs, p.sceneUpdateMs, p.physicsStepMs, p.sceneDrawMs);
		ImGui::Text("MV %.2f / DXR構築 %.2f / DXR発行 %.2f / DXR合成 %.2f ms",
			p.motionVectorMs, p.dxrBuildMs, p.dxrDispatchMs, p.dxrCompositeMs);
		if (waitTotal > 3.0)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.20f, 1.0f),
				"Wait is large: check Limiter / DXGI latency / Fence / Present before lowering rendering quality.");
		}
	}
}

void RenderSettingsWindow::DrawColorGradingSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("最終色・カラーグレーディングLUT###Final Color / Color Grading LUT", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::TextWrapped("このパスは最終カラーグレーディングのみです。PBR・IBL・SSGI・GTAO・Fog・Bloomは直前までLinear HDRを維持します。");

		if (ImGui::Button("ニュートラル色調###Neutral Grade"))
		{
			renderer.m_finalExposure = 1.0f;
			renderer.m_colorGradeContrast = 1.0f;
			renderer.m_colorGradeSaturation = 1.0f;
			renderer.m_colorGradeTemperature = 0.0f;
			renderer.m_colorGradeTint = 0.0f;
			renderer.m_colorGradeShadowLift = 0.0f;
			renderer.m_colorGradeShadowThreshold = 0.30f;
			renderer.m_colorGradeLift = DirectX::XMFLOAT3(0.0f, 0.0f, 0.0f);
			renderer.m_colorGradeGamma = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
			renderer.m_colorGradeGain = DirectX::XMFLOAT3(1.0f, 1.0f, 1.0f);
			renderer.m_colorGradeLutIntensity = 0.0f;
		}
		ImGui::SameLine();
		if (ImGui::Button("柔らかいシネマ調###Soft Cinematic"))
		{
			renderer.m_finalExposure = 1.0f;
			renderer.m_colorGradeContrast = 1.08f;
			renderer.m_colorGradeSaturation = 1.05f;
			renderer.m_colorGradeTemperature = 0.06f;
			renderer.m_colorGradeTint = 0.01f;
			renderer.m_colorGradeShadowLift = 0.015f;
			renderer.m_colorGradeShadowThreshold = 0.32f;
			renderer.m_colorGradeLift = DirectX::XMFLOAT3(-0.005f, -0.003f, 0.000f);
			renderer.m_colorGradeGamma = DirectX::XMFLOAT3(1.00f, 1.00f, 0.98f);
			renderer.m_colorGradeGain = DirectX::XMFLOAT3(1.02f, 1.01f, 0.98f);
		}

		ImGui::SeparatorText("主設定");
		ImGui::SliderFloat("露出###Exposure", &renderer.m_finalExposure, 0.0f, 2.0f, "%.3f");
		ImGui::SliderFloat("コントラスト###Contrast", &renderer.m_colorGradeContrast, 0.0f, 2.0f, "%.3f");
		ImGui::SliderFloat("彩度###Saturation", &renderer.m_colorGradeSaturation, 0.0f, 2.0f, "%.3f");
		ImGui::SliderFloat("色温度###Temperature", &renderer.m_colorGradeTemperature, -1.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("色調###Tint", &renderer.m_colorGradeTint, -1.0f, 1.0f, "%.3f");

		ImGui::SeparatorText("リフト・ガンマ・ゲイン");
		ImGui::SliderFloat("影の持ち上げ量###Shadow Lift", &renderer.m_colorGradeShadowLift, 0.0f, 0.25f, "%.4f");
		ImGui::SliderFloat("影のしきい値###Shadow Threshold", &renderer.m_colorGradeShadowThreshold, 0.02f, 1.0f, "%.3f");
		ImGui::SliderFloat3("リフト（RGB）###Lift RGB", &renderer.m_colorGradeLift.x, -0.25f, 0.25f, "%.4f");
		ImGui::SliderFloat3("ガンマ（RGB）###Gamma RGB", &renderer.m_colorGradeGamma.x, 0.20f, 3.0f, "%.3f");
		ImGui::SliderFloat3("ゲイン（RGB）###Gain RGB", &renderer.m_colorGradeGain.x, 0.0f, 3.0f, "%.3f");

		ImGui::SeparatorText("出力ディザ・バンディング");
		ImGui::SliderFloat("ディザ強度（LSB）###Dither Strength (LSB)", &renderer.m_outputDitherStrength, 0.0f, 2.0f, "%.2f");
		ImGui::SetItemTooltip(
			"最終出力を 8bit / 10bit へ丸める直前に、三角分布ノイズを 1LSB 幅で足す。\n"
			"空・霧・暗部のグラデーションに出る縞（バンディング）を粒状感へ置き換える。\n"
			"0 で無効。1.0 が標準。バックバッファが 10bit / HDR10 のときは自動で刻み幅を合わせる。");

		ImGui::SeparatorText("映画的な空気感（3Dシーンのみ）");
		{
			auto& look = ShaderManager::Instance().PostProcess().EditCinematicLook();
			ImGui::Checkbox("有効###Cinematic Look Enable", &look.enable);
			ImGui::SameLine();
			if (ImGui::Button("既定値###Cinematic Look Default"))
			{
				look = PostProcessShader::CinematicLookSettings{};
			}
			ImGui::SameLine();
			if (ImGui::Button("強め###Cinematic Look Strong"))
			{
				look = PostProcessShader::CinematicLookSettings{};
				look.chromaticAberration = 2.6f;
				look.grain = 0.07f;
				look.vignette = 0.32f;
				look.muted = 0.24f;
				look.splitTone = 0.85f;
				look.blackHaze = 0.006f;
			}
			ImGui::SliderFloat("色ずれ（px）###Chromatic Aberration", &look.chromaticAberration, 0.0f, 6.0f, "%.2f");
			ImGui::SliderFloat("フィルムグレイン###Film Grain", &look.grain, 0.0f, 0.15f, "%.3f");
			ImGui::SliderFloat("周辺減光###Cinematic Vignette", &look.vignette, 0.0f, 0.8f, "%.2f");
			ImGui::SliderFloat("彩度を沈める###Muted", &look.muted, 0.0f, 0.6f, "%.2f");
			ImGui::SliderFloat("青緑/暖色の寄せ###Split Tone", &look.splitTone, 0.0f, 1.0f, "%.2f");
			ImGui::SliderFloat("黒の霞###Black Haze", &look.blackHaze, 0.0f, 0.02f, "%.4f");
			ImGui::ColorEdit3("霞の色###Haze Color", &look.hazeColor.x);
			ImGui::SetItemTooltip(
				"UI を描く前の 3D シーンだけに掛ける。\n"
				"色ずれ・グレイン・沈んだ彩度・暗部の青緑と明部の暖色・乳白色の黒・周辺減光で、\n"
				"実写寄りの映像のような空気の層を足す。");
		}

		ImGui::SeparatorText("2D LUT");
		ImGui::InputText("LUTパス###LUT Path", renderer.m_colorGradeLutPath, IM_ARRAYSIZE(renderer.m_colorGradeLutPath));
		if (ImGui::Button("Asset/ColorGradingから2D LUTを選択###Select 2D LUT from Asset/ColorGrading"))
		{
			Win32FileDialog::OpenColorGradingLutFileDialog(host.hwnd, renderer.m_colorGradeLutPath, IM_ARRAYSIZE(renderer.m_colorGradeLutPath), false);
		}
		ImGui::SameLine();
		if (ImGui::Button("LUTを読み込む###Load LUT"))
		{
			renderer.m_colorGradeLutLoaded = false;
			renderer.m_colorGradeLutTex.Term();
			if (Win32PathUtils::FileExistsUtf8NoThrow(renderer.m_colorGradeLutPath))
			{
				renderer.m_colorGradeLutLoaded = renderer.m_colorGradeLutTex.LoadFromFile(renderer.m_colorGradeLutPath, Texture::ColorSpace::SRGB);
				if (renderer.m_colorGradeLutLoaded && renderer.m_colorGradeLutIntensity <= 0.0001f)
				{
					renderer.m_colorGradeLutIntensity = 1.0f;
				}
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("LUTを解除###Clear LUT"))
		{
			renderer.m_colorGradeLutLoaded = false;
			renderer.m_colorGradeLutIntensity = 0.0f;
			renderer.m_colorGradeLutTex.Term();
		}
		ImGui::SliderFloat("LUT適用強度###LUT Intensity", &renderer.m_colorGradeLutIntensity, 0.0f, 1.0f, "%.3f");
		ImGui::Text("LUTの状態: %s", renderer.m_colorGradeLutLoaded ? "Loaded" : "Not Loaded");
		ImGui::TextWrapped("対応する2D LUTは256×16・1024×32・4096×64です。sRGBで読み込み、最終SDR/HDR10変換の前に参照します。");
	}
}

void RenderSettingsWindow::DrawShadowSection(FrameRenderer& renderer, const Host& host)
{
if (ImGui::CollapsingHeader("影・CSM###Shadow / CSM", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Text("CSMは4カスケード、4096のシャドウマップ、受光面の法線オフセット、24タップPCF、PCSS風の柔らかな輪郭を使用します。");
		ImGui::SliderFloat("影の強度###Shadow Strength", &renderer.m_shadowStrength, 0.0f, 1.5f, "%.3f");
		ImGui::SliderFloat("影の柔らかさ###Shadow Softness", &renderer.m_shadowSoftness, 0.25f, 4.0f, "%.3f");
		ImGui::SliderFloat("影のPCF半径###Shadow PCF Radius", &renderer.m_shadowPcfRadius, 0.25f, 4.0f, "%.3f");

		ImGui::SeparatorText("ゲーム中の影の輪郭");
		ImGui::Checkbox("影の輪郭を有効化###Enable Shadow Border", &renderer.m_shadowOutlineEnabled);
		if (renderer.m_shadowOutlineEnabled)
		{
			ImGui::SliderFloat("影の輪郭強度###Shadow Border Strength", &renderer.m_shadowOutlineStrength, 0.0f, 1.8f, "%.2f");
			ImGui::SliderFloat("影の輪郭幅###Shadow Border Width", &renderer.m_shadowOutlineWidth, 0.5f, 5.0f, "%.2f");
			ImGui::SliderFloat("影の輪郭の暗さ###Shadow Border Darkness", &renderer.m_shadowOutlineDarkness, 0.0f, 1.0f, "%.2f");
		}
		ImGui::TextDisabled("青い輪郭は日没前後に最も強くなります。均一な影の面とカスケード境界は対象外です。");

		ImGui::SliderFloat("接触影の硬化###Contact Hardening", &renderer.m_shadowContactHardening, 0.0f, 1.5f, "%.3f");

		ImGui::SeparatorText("接触影の比較");
		ImGui::Checkbox("接触影を有効化###Contact Shadow Enable", &renderer.m_contactShadowEnabled);
		ImGui::SameLine();
		if (ImGui::SmallButton("オフ##ContactShadow")) { renderer.m_contactShadowEnabled = false; renderer.m_contactShadowDebugMode = 0; }
		ImGui::SameLine();
		if (ImGui::SmallButton("オン##ContactShadow")) { renderer.m_contactShadowEnabled = true; renderer.m_contactShadowDebugMode = 0; }
		ImGui::SameLine();
		if (ImGui::SmallButton("リセット##ContactShadow"))
		{
			renderer.m_contactShadowEnabled = true;
			renderer.m_contactShadowStrength = 1.18f;
			renderer.m_contactShadowRayLength = 0.66f;
			renderer.m_contactShadowThickness = 0.070f;
			renderer.m_contactShadowFadeDistance = 150.0f;
			renderer.m_contactShadowIndirectStrength = 0.12f;
			renderer.m_contactShadowContrast = 0.86f;
			renderer.m_contactShadowDebugMode = 0;
		}
		const char* contactDebugItems[] = {
			"通常",
			"接触影マスク×4",
			"生レイマスク×5",
			"局所接触影×5",
			"最終直接影",
			"差分×7",
			"CSMのみ",
			"Deferred深度の有効領域"
		};
		ImGui::Combo("接触影のデバッグ表示###Contact Debug View", &renderer.m_contactShadowDebugMode, contactDebugItems, IM_ARRAYSIZE(contactDebugItems));
		ImGui::SliderFloat("接触影の強度###Contact Strength", &renderer.m_contactShadowStrength, 0.0f, 1.60f, "%.3f");
		ImGui::SliderFloat("接触影のレイ長###Contact Ray Length", &renderer.m_contactShadowRayLength, 0.03f, 0.95f, "%.3f");
		ImGui::SliderFloat("接触影の厚み###Contact Thickness", &renderer.m_contactShadowThickness, 0.004f, 0.115f, "%.3f");
		ImGui::SliderFloat("接触影のフェード距離###Contact Fade Distance", &renderer.m_contactShadowFadeDistance, 1.0f, 180.0f, "%.1f");
		ImGui::SliderFloat("間接光による接触影の暗化###Contact Indirect Darken", &renderer.m_contactShadowIndirectStrength, 0.0f, 0.25f, "%.3f");
		ImGui::SliderFloat("接触影の密着度###Contact Tightness", &renderer.m_contactShadowContrast, 0.55f, 1.80f, "%.3f");
		ImGui::TextWrapped("既定値は通常表示で目立ち、地形が汚れない程度に調整しています。Contact Mask×4とDifference×7は確認用です。汚れが出る場合はまずRay LengthかThicknessを下げ、SSGIで足元の影が埋まる場合はContact Indirect Darkenを少し上げてください。");

		ImGui::SeparatorText("CSMのバイアス・カスケード");
		ImGui::SliderFloat("法線オフセット###Normal Offset", &renderer.m_shadowNormalOffset, 0.0f, 1.5f, "%.3f");
		ImGui::SliderFloat("深度バイアス###Depth Bias", &renderer.m_shadowBias, 0.0f, 0.0015f, "%.6f");
		ImGui::SliderFloat("ワールドバイアスの上限###Bias World Limit", &renderer.m_shadowBiasWorldLimit, 0.001f, 0.200f, "%.3f m");
		ImGui::TextDisabled("Depth Biasは正規化深度で、カスケードが広いと実際のバイアスが約0.1mになり影がずれます。この設定でワールド空間の上限を決めます。影が離れるなら下げ、自己シャドウの縞が出るなら上げてください。");
		ImGui::SliderFloat("影の描画距離###Shadow Distance", &renderer.m_shadowDistance, 20.0f, 800.0f, "%.1f");
		ImGui::SliderFloat("カスケード分割λ###Cascade Lambda", &renderer.m_shadowCascadeLambda, 0.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("カスケードのフェード###Cascade Fade", &renderer.m_shadowCascadeFade, 0.0f, 25.0f, "%.2f");
		ImGui::TextWrapped("Normal Offsetは光の入射角のtanに応じて増え、側面など光を浅く受ける面で自動調整されます。筋やちらつきが出るなら上げてください。法線方向へ動かすため影が対象から離れにくくなります。Bias World Limitは実際の深度バイアス上限で、影がずれるなら下げ、平面に縞が出るなら上げます。");
	}
}

void RenderSettingsWindow::DrawDxrReflectionSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("DXR反射のみ###DXR Reflection Only", ImGuiTreeNodeFlags_DefaultOpen))
	{
		// DXR単独確認用。TLAS/Transform同期のデバッグ中はSSRを混ぜない。
		renderer.m_ssrSettings.enable = false;
		renderer.m_ssrSettings.debugMode = 0;
		renderer.m_enableSSRTemporal = false;
		renderer.m_dxrReflectionSettings.traceMode = 0;
		renderer.m_dxrReflectionSettings.skipSsrWhenDxr = true;

		ImGui::Checkbox("DXR反射を有効化###DXR Reflection Enable", &renderer.m_dxrReflectionSettings.enable);
		ImGui::TextDisabled("SSRは無効です。このパネルではDXR結果のみを合成します。");
		if (ImGui::Button("DXR投影物24個の安定化・再利用プリセット###DXR Stable 24 Casters / Reuse Preset"))
		{
			renderer.m_dxrReflectionSettings.traceResolutionDivisor = 4;
			renderer.m_dxrReflectionSettings.enableInstanceBudget = true;
			renderer.m_dxrReflectionSettings.maxDxrInstances = 24;
			renderer.m_dxrReflectionSettings.enableSkinnedCasterLimit = true;
			renderer.m_dxrReflectionSettings.maxSkinnedCasters = 0;
			renderer.m_dxrReflectionSettings.preferFastDxrBuild = true;
			renderer.m_dxrReflectionSettings.reuseStaticReflection = true;
			renderer.m_dxrReflectionSettings.updateOnlyWhenNeeded = true;
			renderer.m_dxrReflectionSettings.allowDynamicReceiverReuse = true;
			renderer.m_dxrReflectionSettings.forceRefreshIntervalFrames = 0;
		}
		if (ImGui::Button("DXR 60FPS統一高速プリセット###DXR 60FPS Unified Fast Preset"))
		{
			// 最速クリーンモード。画面内/画面外のDXRヒットで同じ軽量マテリアルカラーを使う。
			// 画面内ヒットだけテクスチャあり、画面外ヒットは色なし、という混ざった汚さを避ける。
			renderer.m_dxrReflectionSettings.maxDistance = 90.0f;
			renderer.m_dxrReflectionSettings.casterCullDistance = 105.0f;
			renderer.m_dxrReflectionSettings.casterCullPadding = 10.0f;
			renderer.m_dxrReflectionSettings.enableInstanceBudget = true;
			renderer.m_dxrReflectionSettings.maxDxrInstances = 24;
			renderer.m_dxrReflectionSettings.enableSkinnedCasterLimit = true;
			renderer.m_dxrReflectionSettings.maxSkinnedCasters = 0;
			renderer.m_dxrReflectionSettings.skinnedCasterCullDistance = 60.0f;
			renderer.m_dxrReflectionSettings.traceResolutionDivisor = 4;
			renderer.m_dxrReflectionSettings.checkerboardTrace = false;
			renderer.m_dxrReflectionSettings.edgeAwareResolve = false;
			renderer.m_dxrReflectionSettings.fastMaterialOnlyHits = true;
			renderer.m_dxrReflectionSettings.resolveMaterialOnlyColorFromScene = false;
			renderer.m_dxrReflectionSettings.blurLowResReflection = true;
			renderer.m_dxrReflectionSettings.lowResBlurStrength = 1.0f;
			renderer.m_dxrReflectionSettings.lowResBlurRadius = 14.00f;
			renderer.m_dxrReflectionSettings.preferFastDxrBuild = true;
			renderer.m_dxrReflectionSettings.reuseStaticReflection = true;
			renderer.m_dxrReflectionSettings.updateOnlyWhenNeeded = true;
			renderer.m_dxrReflectionSettings.allowDynamicReceiverReuse = true;
			renderer.m_dxrReflectionSettings.forceRefreshIntervalFrames = 0;
			renderer.m_dxrReflectionSettings.enableCpuSkinningMultithread = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("DXR 60FPS統一カラープリセット###DXR 60FPS Unified Color Preset"))
		{
			// 高精度カラーモード。画面外を含む全ヒットでメッシュUV/ベースカラーテクスチャを使う。
			// 60fps付近を維持するため、キャスター上限を下げ、スキンメッシュキャスター条件を厳しくする。
			renderer.m_dxrReflectionSettings.maxDistance = 80.0f;
			renderer.m_dxrReflectionSettings.casterCullDistance = 92.0f;
			renderer.m_dxrReflectionSettings.casterCullPadding = 8.0f;
			renderer.m_dxrReflectionSettings.enableInstanceBudget = true;
			renderer.m_dxrReflectionSettings.maxDxrInstances = 32;
			renderer.m_dxrReflectionSettings.enableSkinnedCasterLimit = true;
			renderer.m_dxrReflectionSettings.maxSkinnedCasters = 1;
			renderer.m_dxrReflectionSettings.skinnedCasterCullDistance = 45.0f;
			renderer.m_dxrReflectionSettings.traceResolutionDivisor = 4;
			renderer.m_dxrReflectionSettings.checkerboardTrace = false;
			renderer.m_dxrReflectionSettings.edgeAwareResolve = false;
			renderer.m_dxrReflectionSettings.fastMaterialOnlyHits = false;
			renderer.m_dxrReflectionSettings.resolveMaterialOnlyColorFromScene = false;
			renderer.m_dxrReflectionSettings.blurLowResReflection = true;
			renderer.m_dxrReflectionSettings.lowResBlurStrength = 1.0f;
			renderer.m_dxrReflectionSettings.lowResBlurRadius = 15.50f;
			renderer.m_dxrReflectionSettings.preferFastDxrBuild = true;
			renderer.m_dxrReflectionSettings.reuseStaticReflection = true;
			renderer.m_dxrReflectionSettings.updateOnlyWhenNeeded = true;
			renderer.m_dxrReflectionSettings.allowDynamicReceiverReuse = true;
			renderer.m_dxrReflectionSettings.forceRefreshIntervalFrames = 0;
			renderer.m_dxrReflectionSettings.enableCpuSkinningMultithread = true;
		}
		ImGui::SliderFloat("DXR強度###DXR Strength", &renderer.m_dxrReflectionSettings.strength, 0.0f, 2.0f, "%.3f");
		ImGui::SliderFloat("DXR最大距離###DXR Max Distance", &renderer.m_dxrReflectionSettings.maxDistance, 1.0f, 500.0f, "%.1f");
		ImGui::Checkbox("DXR投影物の距離カリング###DXR Caster Distance Cull", &renderer.m_dxrReflectionSettings.enableCasterDistanceCull);
		ImGui::SliderFloat("DXR投影物のカリング距離###DXR Caster Cull Distance", &renderer.m_dxrReflectionSettings.casterCullDistance, 10.0f, 500.0f, "%.1f");
		ImGui::SliderFloat("DXR投影物カリングの余白###DXR Caster Cull Padding", &renderer.m_dxrReflectionSettings.casterCullPadding, 0.0f, 80.0f, "%.1f");
		ImGui::TextDisabled("遠方の遮蔽物はレイトレーシング前にTLASから除外します。この値は最大距離より少し大きくしてください。");
		ImGui::Checkbox("DXRインスタンス予算###DXR Instance Budget", &renderer.m_dxrReflectionSettings.enableInstanceBudget);
		ImGui::SliderInt("DXR投影物の最大数###DXR Max Casters", &renderer.m_dxrReflectionSettings.maxDxrInstances, 8, 256);
		ImGui::Checkbox("DXRスキニング投影物の上限###DXR Skinned Caster Limit", &renderer.m_dxrReflectionSettings.enableSkinnedCasterLimit);
		ImGui::SliderInt("DXRスキニング投影物の最大数###DXR Max Skinned Casters", &renderer.m_dxrReflectionSettings.maxSkinnedCasters, 0, 16);
		ImGui::SliderFloat("DXRスキニング物体のカリング距離###DXR Skinned Cull Distance", &renderer.m_dxrReflectionSettings.skinnedCasterCullDistance, 5.0f, 300.0f, "%.1f");
		ImGui::SliderFloat("DXR法線バイアス###DXR Normal Bias", &renderer.m_dxrReflectionSettings.normalBias, 0.0f, 0.30f, "%.3f");
		ImGui::SliderFloat("DXR粗さフェードの開始値###DXR Roughness Fade Start", &renderer.m_dxrReflectionSettings.roughnessFadeStart, 0.0f, 0.95f, "%.3f");
		ImGui::SliderFloat("DXR粗さフェードの終了値###DXR Roughness Fade End", &renderer.m_dxrReflectionSettings.roughnessFadeEnd, 0.02f, 1.0f, "%.3f");
		ImGui::SliderInt("DXRトレース解像度の除数###DXR Trace Resolution Divisor", &renderer.m_dxrReflectionSettings.traceResolutionDivisor, 1, 4);
		ImGui::TextDisabled("速度重視なら分割率4、チェッカーボード無効、低解像度Fogぼかし有効を推奨します。60fpsの安定にはUnified Fast、画面外のテクスチャ色が必要ならUnified Colorを選んでください。");
		ImGui::Checkbox("DXR市松模様トレース###DXR Checkerboard Trace", &renderer.m_dxrReflectionSettings.checkerboardTrace);
		ImGui::Checkbox("DXRエッジ考慮リゾルブ###DXR Edge-Aware Resolve", &renderer.m_dxrReflectionSettings.edgeAwareResolve);
		ImGui::SliderFloat("DXRエッジ考慮リゾルブの強度###DXR Edge-Aware Resolve Strength", &renderer.m_dxrReflectionSettings.edgeAwareResolveStrength, 0.0f, 1.0f, "%.3f");
		ImGui::TextDisabled("チェッカーボードはシャープさ重視です。軽量な柔らかい反射を使う場合は無効を推奨します。");
		ImGui::Checkbox("DXRマテリアル限定ヒットを高速化###DXR Fast Material-Only Hits", &renderer.m_dxrReflectionSettings.fastMaterialOnlyHits);
		ImGui::TextDisabled("有効時は最速の統一色近似になります。無効時は画面外ヒットのUV・テクスチャ色を正確に取得しますが、FPS低下時は最大遮蔽物数を減らしてください。");
		ImGui::Checkbox("DXRヒット色をシーンから高速取得###DXR Resolve Fast Hit Color From Scene", &renderer.m_dxrReflectionSettings.resolveMaterialOnlyColorFromScene);
		ImGui::TextDisabled("見た目を揃えるなら無効にしてください。有効時は画面内のヒットだけシーンのテクスチャ色を使い、画面外は近似色を使います。");
		ImGui::Checkbox("DXR低解像度反射をぼかす###DXR Blur Low Resolution Reflection", &renderer.m_dxrReflectionSettings.blurLowResReflection);
		ImGui::SliderFloat("DXR低解像度ぼかし強度###DXR LowRes Blur Strength", &renderer.m_dxrReflectionSettings.lowResBlurStrength, 0.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("DXR低解像度フォグのぼかし半径###DXR LowRes Fog Blur Radius", &renderer.m_dxrReflectionSettings.lowResBlurRadius, 0.0f, 24.0f, "%.2f");
		ImGui::TextDisabled("霧がかった低解像度モードでは半径12～18、強度1.0を推奨します。カメラ静止時は結果を再利用してちらつきを抑えます。");
		ImGui::Checkbox("DXR高速ASビルドを優先###DXR Prefer Fast AS Build", &renderer.m_dxrReflectionSettings.preferFastDxrBuild);
		ImGui::Checkbox("DXR静的反射を再利用###DXR Reuse Static Reflection", &renderer.m_dxrReflectionSettings.reuseStaticReflection);
		ImGui::Checkbox("DXR必要時のみ更新###DXR Update Only When Needed", &renderer.m_dxrReflectionSettings.updateOnlyWhenNeeded);
		ImGui::Checkbox("DXR動的レシーバー再利用を許可###DXR Allow Dynamic Receiver Reuse", &renderer.m_dxrReflectionSettings.allowDynamicReceiverReuse);
		ImGui::SliderInt("DXR強制更新間隔###DXR Force Refresh Interval", &renderer.m_dxrReflectionSettings.forceRefreshIntervalFrames, 0, 120);
		ImGui::TextDisabled("0で強制更新なし。水面や鏡が不安定なら2～4を試してください。FPS安定を優先するなら0にして、構成変更時だけDXRを更新します。");
		ImGui::Checkbox("DXR CPUスキニングをマルチスレッド化###DXR CPU Skinning Multithread", &renderer.m_dxrReflectionSettings.enableCpuSkinningMultithread);
		ImGui::SliderInt("DXRスキニングのスレッド化しきい値###DXR Skinning Thread Threshold", &renderer.m_dxrReflectionSettings.cpuSkinningThreadThresholdVertices, 0, 20000);
		const char* dxrDebugItems[] = { "通常", "ヒットマスク", "反射のみ", "ヒット種別" };
		ImGui::Combo("DXRデバッグ###DXR Debug", &renderer.m_dxrReflectionSettings.debugMode, dxrDebugItems, IM_ARRAYSIZE(dxrDebugItems));
		ImGui::Text("DXR: %s", DxrReflection::InstanceRef().IsReady() ? "ready" : (DxrReflection::InstanceRef().IsSupported() ? "supported / init failed" : "not supported"));
		ImGui::Text("DXRインスタンス数: %u", DxrReflection::InstanceRef().GetRegisteredInstanceCount());
		const auto& dxrProfile = DxrReflection::InstanceRef().GetLastCpuProfile();
		ImGui::Text("DXR再利用: %s / 構成変更: %s / 静止フレーム: %u",
			dxrProfile.reusedPreviousOutput ? "yes" : "no",
			dxrProfile.signatureChanged ? "yes" : "no",
			static_cast<unsigned int>(dxrProfile.framesSinceLastFullUpdate));
		ImGui::TextWrapped("DXRの状態: %s", DxrReflection::InstanceRef().GetStatusText().c_str());
	}
}

void RenderSettingsWindow::DrawSsgiSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("SSGI", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("SSGIを有効化###SSGI Enable", &renderer.m_ssgiSettings.enable);
		ImGui::SliderFloat("SSGI光量###SSGI Intensity", &renderer.m_ssgiSettings.intensity, 0.0f, 1.60f, "%.3f");
		ImGui::SliderFloat("SSGI半径###SSGI Radius", &renderer.m_ssgiSettings.radius, 0.05f, 3.00f, "%.3f");
		ImGui::SliderFloat("SSGI彩度###SSGI Saturation", &renderer.m_ssgiSettings.saturation, 0.0f, 1.80f, "%.3f");
		ImGui::SliderFloat("SSGI最大バウンス数###SSGI Max Bounce", &renderer.m_ssgiSettings.maxBounce, 0.25f, 4.50f, "%.3f");
		ImGui::SliderFloat("SSGI厚み###SSGI Thickness", &renderer.m_ssgiSettings.thickness, 0.05f, 2.00f, "%.3f");
		ImGui::SliderFloat("SSGI法線バイアス###SSGI Normal Bias", &renderer.m_ssgiSettings.normalBias, 0.0f, 0.40f, "%.3f");
		ImGui::SliderFloat("SSGI最大半径（px）###SSGI Max Radius Px", &renderer.m_ssgiSettings.maxRadiusPx, 4.0f, 128.0f, "%.1f");
		ImGui::SliderFloat("SSGIフェード距離###SSGI Fade Distance", &renderer.m_ssgiSettings.fadeDistance, 10.0f, 250.0f, "%.1f");
		ImGui::SliderInt("SSGI方向数###SSGI Directions", &renderer.m_ssgiSettings.directionCount, 4, 12);
		ImGui::SliderInt("SSGIステップ数###SSGI Steps", &renderer.m_ssgiSettings.stepCount, 2, 8);
		const char* ssgiDebugItems[] = { "通常", "間接光のみ", "適用マスク", "表示確認" };
		ImGui::Combo("SSGIデバッグ###SSGI Debug", &renderer.m_ssgiDebugMode, ssgiDebugItems, IM_ARRAYSIZE(ssgiDebugItems));
		ImGui::Text("表示確認を有効にしても画面が変わらない場合、SSGIの結果が最終合成に届いていません。");
	}
}

void RenderSettingsWindow::DrawGtaoSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("GTAO", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("GTAOを有効化###GTAO Enable", &renderer.m_gtaoSettings.enable);
		ImGui::SliderFloat("GTAO強度###GTAO Strength", &renderer.m_gtaoSettings.strength, 0.0f, 6.0f, "%.3f");
		ImGui::SliderFloat("GTAO半径###GTAO Radius", &renderer.m_gtaoSettings.radius, 0.05f, 3.0f, "%.3f");
		ImGui::SliderFloat("GTAOパワー###GTAO Power", &renderer.m_gtaoSettings.power, 0.25f, 3.0f, "%.3f");
		ImGui::SliderFloat("GTAOバイアス###GTAO Bias", &renderer.m_gtaoSettings.bias, 0.0f, 0.30f, "%.3f");
		ImGui::SliderFloat("GTAO厚み###GTAO Thickness", &renderer.m_gtaoSettings.thickness, 0.05f, 1.50f, "%.3f");
		ImGui::SliderInt("GTAO方向数###GTAO Directions", &renderer.m_gtaoSettings.directionCount, 2, 8);
		ImGui::SliderInt("GTAOステップ数###GTAO Steps", &renderer.m_gtaoSettings.stepCount, 1, 4);
		const char* gtaoDebugItems[] = { "通常", "AOマスク", "強調確認" };
		ImGui::Combo("GTAOデバッグ###GTAO Debug", &renderer.m_gtaoDebugMode, gtaoDebugItems, IM_ARRAYSIZE(gtaoDebugItems));
	}
}

void RenderSettingsWindow::DrawShadowQuerySection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("Shadow Query / 日向判定"))
	{
		ImGui::Checkbox("影判定を有効化###Shadow Query Enable", &renderer.m_shadowQueryEnabled);
		ImGui::SetItemTooltip(
			"ゲームプレイの日向判定を、描画が使っているシャドウマップを引いて行うパス。\n"
			"遮蔽物は「描画されたメッシュ」なので、Collider の有無に左右されない。\n"
			"OFF にすると、日向判定を使うゲーム側の処理は物理レイキャストへ戻る。");

		ImGui::Text("準備完了: %s", renderer.m_shadowQuery.IsReady() ? "yes" : "no");
		if (!renderer.m_shadowQuery.IsReady())
			ImGui::TextWrapped("最後のエラー: %s", renderer.m_shadowQuery.GetLastError());
		ImGui::Text("今回の問い合わせ点: %u / %u",
			renderer.m_shadowQueryLastCount, RuntimeShadowQuery::kMaxPoints);
		ImGui::Text("結果の遅延: %uフレーム", renderer.m_shadowQueryLatencyFrames);
		ImGui::TextDisabled(
			"影のサンプリング関数は DeferredShadowSampling.hlsli を描画と共有しています。\n"
			"ここを直すと見た目とゲーム判定が同時に変わります。片方だけ変わることはありません。");
	}
}

void RenderSettingsWindow::DrawGroundIndicatorSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("Ground Indicator / 視界コーン・攻撃予告"))
	{
		ImGui::Checkbox("地面インジケーターを有効化###Ground Indicator Enable", &renderer.m_groundIndicatorEnabled);
		ImGui::SetItemTooltip(
			"視界コーンと攻撃予告を、深度からワールド座標を復元して\n"
			"ピクセル単位で地面へ投影するパス。メッシュを持たないので\n"
			"分割数が無く、坂や階段にも自動で沿う。");

		ImGui::Text("準備完了: %s", renderer.m_groundIndicator.IsReady() ? "yes" : "no");
		ImGui::Text("今回のインジケーター: %u / %u",
			RuntimeGroundIndicators::GetCount(),
			RuntimeGroundIndicators::kMaxIndicators);
		ImGui::TextDisabled(
			"個々の色・範囲・遮蔽は cmp_VisionConeVisualizer / cmp_AttackTelegraph 側で設定します。");
		ImGui::TextDisabled("霧の後・Bloom の前に描くので、輪の明るさは Bloom が拾います。");
	}
}

void RenderSettingsWindow::DrawPlainFogSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("Plain Fog / 普通の距離霧"))
	{
		ImGui::Checkbox("通常フォグを有効化###Plain Fog Enable", &renderer.m_plainFogSettings.enable);
		ImGui::SliderFloat("密度###Density", &renderer.m_plainFogSettings.density, 0.0f, 0.25f, "%.4f");
		ImGui::SliderFloat("開始距離###Start Distance", &renderer.m_plainFogSettings.startDistance, 0.0f, 300.0f, "%.1f");
		ImGui::SliderFloat("終了距離###End Distance", &renderer.m_plainFogSettings.endDistance, 1.0f, 800.0f, "%.1f");
		ImGui::SliderFloat("最大不透明度###Max Opacity", &renderer.m_plainFogSettings.maxOpacity, 0.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("空のフォグ量###Sky Fog Amount", &renderer.m_plainFogSettings.skyFogAmount, 0.0f, 1.0f, "%.3f");
		ImGui::ColorEdit3("フォグ色###Fog Color", &renderer.m_plainFogSettings.color.x);
		ImGui::Checkbox("高さフォグ###Height Fog", &renderer.m_plainFogSettings.heightFogEnabled);
		ImGui::SliderFloat("基準高度###Base Height", &renderer.m_plainFogSettings.baseHeight, -200.0f, 200.0f, "%.1f");
		ImGui::SliderFloat("高さ方向の減衰###Height Falloff", &renderer.m_plainFogSettings.heightFalloff, 0.0f, 1.0f, "%.4f");
		ImGui::SliderFloat("高さフォグの強度###Height Strength", &renderer.m_plainFogSettings.heightStrength, 0.0f, 1.0f, "%.3f");
		if (ImGui::Button("柔らかい霧のプリセット###Soft Mist Preset"))
		{
			renderer.m_plainFogSettings.enable = true;
			renderer.m_plainFogSettings.density = 0.014f;
			renderer.m_plainFogSettings.startDistance = 12.0f;
			renderer.m_plainFogSettings.endDistance = 220.0f;
			renderer.m_plainFogSettings.maxOpacity = 0.62f;
			renderer.m_plainFogSettings.skyFogAmount = 0.06f;
			renderer.m_plainFogSettings.color = DirectX::XMFLOAT3(0.68f, 0.76f, 0.84f);
			renderer.m_plainFogSettings.heightFogEnabled = false;
		}
		ImGui::SameLine();
		if (ImGui::Button("濃霧プリセット###Dense Fog Preset"))
		{
			renderer.m_plainFogSettings.enable = true;
			renderer.m_plainFogSettings.density = 0.040f;
			renderer.m_plainFogSettings.startDistance = 3.0f;
			renderer.m_plainFogSettings.endDistance = 120.0f;
			renderer.m_plainFogSettings.maxOpacity = 0.92f;
			renderer.m_plainFogSettings.skyFogAmount = 0.24f;
			renderer.m_plainFogSettings.color = DirectX::XMFLOAT3(0.72f, 0.76f, 0.78f);
			renderer.m_plainFogSettings.heightFogEnabled = true;
			renderer.m_plainFogSettings.baseHeight = 12.0f;
			renderer.m_plainFogSettings.heightFalloff = 0.045f;
			renderer.m_plainFogSettings.heightStrength = 0.42f;
		}
		ImGui::SameLine();
		if (ImGui::Button("オフ##PlainFog"))
		{
			renderer.m_plainFogSettings.enable = false;
		}
		ImGui::TextDisabled("Depthから距離を見て霧色を混ぜる軽い霧です。光筋や影を計算するVolumetricFogではありません。");
	}
}

void RenderSettingsWindow::DrawVolumetricFogSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("ボリューメトリックフォグ###Volumetric Fog"))
	{
		ImGui::Checkbox("フォグを有効化###Fog Enable", &renderer.m_volumetricFogSettings.enable);
		ImGui::SliderFloat("フォグ密度###Fog Density", &renderer.m_volumetricFogSettings.density, 0.0f, 0.12f, "%.4f");
		ImGui::SliderFloat("フォグ開始距離###Fog Start Distance", &renderer.m_volumetricFogSettings.startDistance, 0.0f, 120.0f, "%.1f");
		ImGui::SliderFloat("フォグ最大距離###Fog Max Distance", &renderer.m_volumetricFogSettings.maxDistance, 10.0f, 400.0f, "%.1f");
		ImGui::SliderFloat("フォグ高さ方向の減衰###Fog Height Falloff", &renderer.m_volumetricFogSettings.heightFalloff, 0.0f, 1.0f, "%.3f");
		ImGui::SliderFloat("フォグ光量###Fog Light Intensity", &renderer.m_volumetricFogSettings.lightIntensity, 0.0f, 3.0f, "%.3f");
		ImGui::SliderFloat("フォグ環境光の強度###Fog Ambient Intensity", &renderer.m_volumetricFogSettings.ambientIntensity, 0.0f, 2.0f, "%.3f");
		ImGui::SliderFloat("フォグ異方性###Fog Anisotropy", &renderer.m_volumetricFogSettings.anisotropy, -0.20f, 0.90f, "%.3f");
		ImGui::SliderFloat("光芒の強度###Light Shafts Strength", &renderer.m_volumetricFogSettings.lightShaftStrength, 0.0f, 4.0f, "%.3f");
		ImGui::SliderFloat("光芒の集束###Light Shafts Focus", &renderer.m_volumetricFogSettings.lightShaftFocus, 1.0f, 80.0f, "%.1f");
		ImGui::SliderFloat("空のフォグ量###Sky Fog Amount", &renderer.m_volumetricFogSettings.skyFogAmount, 0.0f, 1.0f, "%.3f");
		ImGui::TextWrapped("光芒は朝夕に太陽付近を見ると確認しやすく、Fog DebugをInscatteringにすると見分けやすくなります。Sky Fog AmountでHDRIの空を残しつつ光芒を表示します。");
		ImGui::SliderFloat("フォグ影の強度###Fog Shadow Strength", &renderer.m_volumetricFogSettings.shadowStrength, 0.0f, 1.5f, "%.3f");
		ImGui::SliderFloat("フォグ影の柔らかさ###Fog Shadow Softness", &renderer.m_volumetricFogSettings.shadowSoftness, 0.1f, 4.0f, "%.3f");
		ImGui::SliderFloat("霧の濃淡###Fog Noise Amount", &renderer.m_volumetricFogSettings.noiseAmount, 0.0f, 1.0f, "%.2f");
		ImGui::SliderFloat("濃淡の細かさ###Fog Noise Scale", &renderer.m_volumetricFogSettings.noiseScale, 0.005f, 0.30f, "%.3f");
		ImGui::SliderFloat("霧が流れる速さ###Fog Wind Speed", &renderer.m_volumetricFogSettings.windSpeed, 0.0f, 6.0f, "%.2f");
		ImGui::SliderFloat("後方散乱###Fog Back Scatter", &renderer.m_volumetricFogSettings.backScatter, 0.0f, 0.6f, "%.2f");
		ImGui::SliderFloat("点光源・スポットの霧への散乱###Fog Local Light Scattering", &renderer.m_volumetricFogSettings.localLightScattering, 0.0f, 4.0f, "%.2f");
		ImGui::TextDisabled("点光源・スポットライトはカメラに近い順に最大8個まで霧を照らします（霧の中の影は取りません）。");
		ImGui::SliderInt("フォグのステップ数###Fog Steps", &renderer.m_volumetricFogSettings.stepCount, 8, 128);
		renderer.m_volumetricFogSettings.renderScale = 0.5f;
		ImGui::Text("Fog積分倍率: 0.50（深度考慮合成）");
		ImGui::TextDisabled("Fogだけを半解像度でレイマーチします。シーンカラーはフル解像度を維持します。");
		ImGui::ColorEdit3("フォグのアルベド###Fog Albedo", &renderer.m_volumetricFogSettings.albedo.x);
		const char* fogDebugItems[] = { "通常", "Fog量", "散乱光" };
		ImGui::Combo("フォグのデバッグ表示###Fog Debug", &renderer.m_fogDebugMode, fogDebugItems, IM_ARRAYSIZE(fogDebugItems));
	}
	if (ImGui::CollapsingHeader("太陽のグレア・光芒###Sun Glare"))
	{
		auto& g = renderer.m_sunGlareSettings;
		ImGui::Checkbox("グレアを有効化###Sun Glare Enable", &g.enable);
		ImGui::SliderFloat("光芒（光の筋）###God Ray Strength", &g.godRayStrength, 0.0f, 3.0f, "%.2f");
		ImGui::SliderFloat("光芒の残り方###God Ray Decay", &g.godRayDecay, 0.85f, 0.995f, "%.3f");
		ImGui::SliderFloat("光芒の長さ###God Ray Length", &g.godRayLength, 0.1f, 1.0f, "%.2f");
		ImGui::SliderFloat("光条（放射状の線）###Starburst Strength", &g.starburstStrength, 0.0f, 3.0f, "%.2f");
		ImGui::SliderFloat("ゴースト（六角形）###Ghost Strength", &g.ghostStrength, 0.0f, 3.0f, "%.2f");
		ImGui::SliderFloat("眩しさ（画面の白み）###Glare Strength", &g.glareStrength, 0.0f, 3.0f, "%.2f");
		ImGui::SliderFloat("隠れ判定の範囲###Sun Occlusion Radius", &g.sunRadiusUv, 0.002f, 0.05f, "%.3f");
		ImGui::TextDisabled("太陽が物に隠れた割合は深度から測ります。光芒は隙間から差す分だけ、光条・ゴースト・白みは太陽が見えている分だけ出ます。");
	}
}

void RenderSettingsWindow::DrawTemporalSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("時間方向・TAA・ノイズ除去###Temporal / TAA / Denoise", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Checkbox("TAAを有効化###TAA Enable", &renderer.m_enableTAA);
		ImGui::Checkbox("SSGI時間方向の蓄積###SSGI Temporal Accumulation", &renderer.m_enableSSGITemporal);
		ImGui::Checkbox("GTAO時間方向のノイズ除去###GTAO Temporal Denoise", &renderer.m_enableGTAOTemporal);
		ImGui::Checkbox("オブジェクトのモーションベクトル###Object Motion Vectors", &renderer.m_enableObjectMotionVectors);
		ImGui::Checkbox("静的オブジェクトのMVを自動省略###Auto Skip Static Object MV", &renderer.m_autoSkipObjectMotionVectorsWhenStatic);
		ImGui::SliderFloat("TAA履歴###TAA History", &renderer.m_taaHistoryWeight, 0.0f, 0.95f, "%.3f");
		ImGui::SliderFloat("SSGI履歴###SSGI History", &renderer.m_ssgiTemporalHistoryWeight, 0.0f, 0.95f, "%.3f");
		ImGui::SliderFloat("GTAO履歴###GTAO History", &renderer.m_gtaoTemporalHistoryWeight, 0.0f, 0.92f, "%.3f");
		ImGui::SliderFloat("深度による履歴棄却###Depth Reject", &renderer.m_temporalDepthReject, 0.0001f, 0.0500f, "%.4f");
		ImGui::SliderFloat("履歴クランプの余白###History Clamp Margin", &renderer.m_temporalClampMargin, 0.0f, 0.50f, "%.3f");
		ImGui::SliderFloat("動きによる履歴棄却（px）###Motion Reject Px", &renderer.m_temporalMotionReject, 8.0f, 512.0f, "%.1f");
		ImGui::SliderFloat("リアクティブマスクによる履歴棄却###Reactive Reject", &renderer.m_temporalReactiveFactor, 0.0f, 1.0f, "%.3f");
		const char* temporalDebugItems[] = { "通常", "履歴の重み", "除外マスク", "制限後の履歴" };
		ImGui::Combo("時間方向のデバッグ###Temporal Debug", &renderer.m_temporalDebugMode, temporalDebugItems, IM_ARRAYSIZE(temporalDebugItems));
		if (ImGui::Button("時間方向の履歴をリセット###Reset Temporal Histories"))
		{
			renderer.InvalidateTemporalHistories();
		}
		ImGui::Text("標準TAAは投影行列のジッターを使用します。FSR3はアップスケール中のみTAAパスを置き換えます。");
	}
}

void RenderSettingsWindow::DrawFsr3Section(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("FSR3・シャープネス###FSR3 / Sharpness"))
	{
		ImGui::Checkbox("FSR3を有効化###FSR3 Enable", &renderer.m_useFSR3);
		ImGui::SameLine();
		ImGui::TextDisabled(renderer.m_fsr3.IsReady() ? "(ready)" : "(not initialized)");

		// FSR3 が実際にアップスケールするのは内部解像度 < 出力解像度のときだけ。
		// Release x64 は品質プリセットが無効なので、ここから renderScale を変えられるようにする。
		{
			ImGui::Text("描画倍率: %.2f / 内部=%u×%u → 出力=%u×%u",
				renderer.m_renderScale, renderer.m_internalWidth, renderer.m_internalHeight, host.width, host.height);
			struct ScaleMode { const char* label; float scale; };
			static const ScaleMode kModes[] = {
				{ "Native (1.0)", 1.0f },
				{ "Quality (0.67)", 1.0f / 1.5f },
				{ "Balanced (0.59)", 1.0f / 1.7f },
				{ "Performance (0.5)", 0.5f },
			};
			for (size_t i = 0; i < IM_ARRAYSIZE(kModes); ++i)
			{
				if (i > 0) ImGui::SameLine();
				if (ImGui::Button(kModes[i].label))
				{
					renderer.SetRenderScaleAndRecreate(kModes[i].scale);
				}
			}
			const bool upscalingNow = renderer.m_useFSR3 && renderer.m_fsr3.IsReady() &&
				(renderer.m_internalWidth != host.width || renderer.m_internalHeight != host.height);
			ImGui::Text("アップスケール有効: %s", upscalingNow ? "yes" : "no");
		}

		ImGui::Checkbox("リアクティブマスク（粒子・透明物）###Reactive Mask (particles / transparency)", &renderer.m_fsr3ReactiveMaskEnabled);
		ImGui::SetItemTooltip(
			"半透明・Effekseer パーティクルは動きベクトルを持たないため、FSR3 の履歴に引きずられて残像になる。\n"
			"不透明だけのカラーとの差から reactive マスクを作り、その画素は履歴を弱めて現在フレームを優先させる。");
		ImGui::SameLine();
		ImGui::TextDisabled(renderer.m_fsr3ReactiveGeneratedThisFrame ? "(active)" : "(idle)");
		if (ImGui::Checkbox("シャープネスの上書き###Sharpness Override", &renderer.m_fsrSharpnessOverrideEnable))
		{
			renderer.m_fsrResetHistoryThisFrame = true;
		}
		if (ImGui::SliderFloat("FSR3シャープネス###FSR3 Sharpness", &renderer.m_fsrSharpnessOverride, 0.0f, 1.0f, "%.3f"))
		{
			renderer.m_fsrResetHistoryThisFrame = true;
		}

		ImGui::SeparatorText("フレーム生成（フレーム補間）");
		ImGui::TextWrapped(
			"Upscaler が書き出す dilated depth / dilated MV / reconstructed prev depth と "
			"Optical Flow から中間フレームを生成し、FidelityFX の Frame Interpolation SwapChain が "
			"「補間フレーム → 実フレーム」の順にペーシングして提示する。"
			"renderScale=1.0 でも Upscaler を Native AA として回す。");

		if (ImGui::Checkbox("フレーム生成を有効化###Frame Generation Enable", &renderer.m_fsr3FrameGenEnabled))
		{
			// SwapChain の差し替えを伴うので、コマンドリストが閉じている次フレーム開始前に適用する。
			renderer.m_fsr3FrameGenApplyRequested = true;
		}

		ImGui::Checkbox("エディターUI表示中も生成###Generate While Editor UI Visible", &renderer.m_fsr3FrameGenAllowWithEditorUi);
		ImGui::SetItemTooltip(
			"通常はエディタ UI を隠した（F1）ゲーム画面でだけ補間する。\n"
			"エディタ表示中は画面の大半が ImGui で、3D のモーションベクトルと一致しないため。");

		ImGui::Checkbox("デバッグ：補間フレームのみ表示###Debug: Present Interpolated Only", &renderer.m_fsr3FrameGenOnlyInterpolated);
		ImGui::SetItemTooltip("補間フレームだけを表示する。補間結果の破綻を目で確認する検証用。");
		ImGui::Checkbox("デバッグ：ティアリングライン###Debug: Tear Lines", &renderer.m_fsr3FrameGenDebugTearLines);
		ImGui::Checkbox("デバッグ：FFX表示###Debug: FFX Debug View", &renderer.m_fsr3FrameGenDebugView);

		const bool fiSwapChain = Dx12Device::Instance().IsFrameInterpolationSwapChainEnabled();
		ImGui::Text("フレーム補間SwapChain: %s", fiSwapChain ? "yes" : "no");
		ImGui::Text("準備完了: %s", renderer.m_fsr3FrameGen.IsReady() ? "yes" : "no");
		ImGui::Text("前フレームで補間生成: %s", renderer.m_fsr3FrameGenActiveThisFrame ? "yes" : "no");
		ImGui::Text("発行した補間フレーム数: %llu", (unsigned long long)renderer.m_fsr3FrameGen.GetDispatchCount());
		if (renderer.m_fsr3FrameGenEnabled && !renderer.m_fsr3FrameGenActiveThisFrame && renderer.m_fsr3FrameGen.IsReady() &&
			ImGuiManager::Instance().GetEditorUiVisible() && !renderer.m_fsr3FrameGenAllowWithEditorUi)
		{
			ImGui::TextDisabled("エディタUI表示中は停止します（F1でエディタUIを非表示）。");
		}
		if (renderer.m_fsr3FrameGenInitFailed)
		{
			ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "Init failed");
		}
		if (!renderer.m_fsr3FrameGenLastError.empty())
		{
			ImGui::TextWrapped("最後のエラー: %s", renderer.m_fsr3FrameGenLastError.c_str());
		}
	}
}

void RenderSettingsWindow::DrawShaderHotReloadSection()
{
	if (!ImGui::CollapsingHeader("シェーダーのホットリロード###Shader Hot Reload")) return;

	auto& hot = ShaderHotReload::Instance();
	const ShaderHotReload::Status st = hot.GetStatus();

	bool enabled = st.enabled;
	if (ImGui::Checkbox("シェーダーファイルを監視###Watch shader files", &enabled)) hot.SetEnabled(enabled);
	ImGui::SetItemTooltip(
		".hlsl / .hlsli を保存すると、検証コンパイルが通った時だけ PSO を作り直す。\n"
		"コンパイルエラーの時は古いシェーダーのまま描画を続け、エラーを下に表示する。");
	ImGui::SameLine();
	if (ImGui::Button("すべて今すぐ再読み込み###Reload all now")) hot.RequestReloadAll();

	const char* stateText = "Idle";
	switch (st.state)
	{
	case ShaderHotReload::State::Debouncing: stateText = "Change detected..."; break;
	case ShaderHotReload::State::Validating: stateText = "Validating (background)..."; break;
	default: break;
	}
	ImGui::Text("状態: %s", stateText);
	ImGui::Text("監視中: %uファイル / %uフォルダー / %uコンパイル記録", st.watchedFiles, st.watchedFolders, st.compileRecords);
	ImGui::Text("Pipelineグループ: %u / 再読み込み: %u（直近%.1f ms）", st.reloaders, st.reloadCount, st.lastReloadMs);
	if (!st.lastMessage.empty()) ImGui::TextWrapped("%s", st.lastMessage.c_str());

	if (!st.lastErrors.empty())
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
		ImGui::TextUnformatted("コンパイルエラー:");
		ImGui::PopStyleColor();
		ImGui::BeginChild("##ShaderHotReloadErrors", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 8.0f), ImGuiChildFlags_Borders);
		ImGui::TextUnformatted(st.lastErrors.c_str());
		ImGui::EndChild();
	}
	ImGui::TextDisabled("SpriteShader はビルド時に埋め込んだバイトコード（.shaderInc）を使うため対象外。");
}

void RenderSettingsWindow::DrawJobSystemSection(FrameRenderer& renderer, const Host& host)
{
	if (ImGui::CollapsingHeader("CPUジョブシステム###CPU Job System"))
	{
		auto& jobs = JobSystem::Instance();
		bool jobsEnabled = jobs.IsEnabled();
		if (ImGui::Checkbox("並列ジョブを有効化###Parallel Jobs Enable", &jobsEnabled))
		{
			jobs.SetEnabled(jobsEnabled);
		}
		ImGui::SetItemTooltip(
			"OFF にすると、ジョブは呼び出しスレッドで順に実行される。\n"
			"ON/OFF で Scene Update の時間を比べると、並列化の効果が分かる。");
		ImGui::Text("ワーカースレッド: %u（＋メインスレッド）", jobs.GetWorkerCount());
		ImGui::Text("実行済みジョブ合計: %llu", (unsigned long long)jobs.GetExecutedJobCount());
		ImGui::Text("シーン更新（CPU）: %.3f ms", (*host.lastCpuFrameProfile).sceneUpdateMs);
		ImGui::TextDisabled(
			"並列化対象: ボーン評価(sys_ModelAnimator) / Transform 親子計算(TransformHierarchySystem・sys_RenderTransform)\n"
			"/ 描画インスタンスのパス別ソート(StandardShader::End)");

		ImGui::SeparatorText("バックグラウンドジョブ");
		ImGui::Text("バックグラウンドスレッド数: %u (1 本は High 専用)", jobs.GetBackgroundWorkerCount());
		ImGui::Text("待機・実行中: %u", jobs.GetBackgroundPendingCount());
		ImGui::TextDisabled(
			"High: シーン JSON 読み込み / HDRI 読み込み\n"
			"Low : シーン先読み / アセットのファイルキャッシュ先読み / 静的コライダー構築");

		ImGui::SeparatorText("CPUスコープ計測");
		bool profilerEnabled = Debug::CpuScopeProfiler::IsEnabled();
		if (ImGui::Checkbox("有効化（ECS System／メインループ）###Enable (ECS System / main loop blocks)", &profilerEnabled))
		{
			Debug::CpuScopeProfiler::Reset();
			(*host.cpuScopeProfilerFrames) = 0;
			Debug::CpuScopeProfiler::SetEnabled(profilerEnabled);
		}
		if (profilerEnabled)
		{
			ImGui::SameLine();
			if (ImGui::Button("リセット###Reset"))
			{
				Debug::CpuScopeProfiler::Reset();
				(*host.cpuScopeProfilerFrames) = 0;
			}
			ImGui::Text("フレーム数: %u", (*host.cpuScopeProfilerFrames));
			const std::string report = Debug::CpuScopeProfiler::BuildReport((*host.cpuScopeProfilerFrames), 25);
			ImGui::TextUnformatted(report.c_str());
		}
	}
}
