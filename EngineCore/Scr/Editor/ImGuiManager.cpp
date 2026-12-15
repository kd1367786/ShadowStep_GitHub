#include "ImGuiManager.h"
#include "Framework/Core/EngineEvents.h"
#include "Framework/Platform/Win32PathUtils.h"
#include "Framework/Runtime/EditorRuntimeState.h"
#include "Editor/EditorBridgeRegistration.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx12.h"
#include "ImGuizmo.h"


#if defined(_MSC_VER)
#pragma execution_character_set("utf-8")
#endif

namespace
{
	constexpr float kJapaneseUiFontSize = 18.0f;

#ifndef WM_POINTERWHEEL
	constexpr UINT WM_POINTERWHEEL = 0x024E;
#endif
#ifndef WM_POINTERHWHEEL
	constexpr UINT WM_POINTERHWHEEL = 0x024F;
#endif

	static bool FeedPointerWheelToImGui(UINT msg, WPARAM wParam)
	{
		if (!ImGui::GetCurrentContext()) return false;
		if (msg != WM_POINTERWHEEL && msg != WM_POINTERHWHEEL) return false;

		const short wheelDelta = static_cast<short>(HIWORD(wParam));
		if (wheelDelta == 0) return false;

		const float wheel = static_cast<float>(wheelDelta) / static_cast<float>(WHEEL_DELTA);
		if (msg == WM_POINTERHWHEEL)
		{
			ImGui::GetIO().AddMouseWheelEvent(wheel, 0.0f);
		}
		else
		{
			ImGui::GetIO().AddMouseWheelEvent(0.0f, wheel);
		}
		return true;
	}

	const ImWchar* GetEditorFullJapaneseGlyphRanges()
	{
		static ImVector<ImWchar> ranges;
		if (!ranges.empty())
		{
			return ranges.Data;
		}

		ImFontGlyphRangesBuilder builder;
		builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesDefault());
		builder.AddRanges(ImGui::GetIO().Fonts->GetGlyphRangesJapanese());

		// Editor UIは親子関係ツリー、Entity名、ノード名などで常用外漢字も表示する。
		// ここで範囲を狭めると□表示や文字化けに見えるため、CJK Unified Ideographsも許可する。
		// グリフは使われた時に動的Bakeされる(先読みはしない)。
		static const ImWchar cjkRanges[] =
		{
			0x2000, 0x206F, // punctuation
			0x3000, 0x30FF, // Japanese punctuation / Hiragana / Katakana
			0x31F0, 0x31FF, // Katakana phonetic extensions
			0x4E00, 0x9FFF, // CJK Unified Ideographs
			0xFF00, 0xFFEF, // Full-width forms
			0,
		};
		builder.AddRanges(cjkRanges);
		builder.AddChar(0xFFFD);
		builder.BuildRanges(&ranges);
		return ranges.Data;
	}

	// Editor既定フォントはEditor UIだけでなく、Font未指定/読み込み待ちのStringRenderや各種ゲームUIの
	// AddText(font, size)でも任意サイズで使われる。ImGui 1.92+は整数pxごとに別Bakeを作るため、
	// 拡大アニメする文字があると毎フレームBake追加→FontAtlas再作成/全面Upload→GPU待ちとなり、
	// FPS急落やImGui_ImplDX12_UpdateTexture()のUpload Buffer確保失敗の原因になる。
	// 決まった段階のサイズだけBakeしてLockし、それ以外のサイズは最も近いBakeをスケールして描く。
	static void LockDefaultFontBakedSizesOnce()
	{
#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
		static bool s_locked = false;
		if (s_locked || !ImGui::GetCurrentContext()) return;

		ImGuiIO& io = ImGui::GetIO();
		ImFont* font = io.FontDefault;
		// Builder は最初の NewFrame() で作られるため、それ以降に一度だけ行う。
		if (!font || !io.Fonts || !io.Fonts->Builder || ImGui::GetFrameCount() <= 0) return;

		const ImGuiStyle& style = ImGui::GetStyle();
		const float uiSize = style.FontSizeBase * style.FontScaleMain * style.FontScaleDpi;
		if (uiSize > 0.0f) font->GetFontBaked(uiSize);

		static const float kLadder[] = { 12.0f, 14.0f, 16.0f, 20.0f, 24.0f, 28.0f, 32.0f, 40.0f, 48.0f, 64.0f, 80.0f, 96.0f, 128.0f, 160.0f, 192.0f, 256.0f };
		for (float size : kLadder)
		{
			font->GetFontBaked(size);
		}
		font->Flags |= ImFontFlags_LockBakedSizes;
		s_locked = true;
#endif
	}

#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
	// D3D12 Deviceが既に削除(TDR/デバイスロスト)されていると、ImGui backend内の
	// CreateCommittedResource()が失敗し ImGui_ImplDX12_UpdateTexture() の IM_ASSERT で止まる。
	// その場合ImGuiは原因ではないので、理由をVisual Studioの出力ウィンドウへ出して描画をやめる。
	bool IsD3D12DeviceAlive_ImGui()
	{
		ID3D12Device* device = Dx12Device::Instance().GetDevice();
		if (!device) return false;

		const HRESULT reason = device->GetDeviceRemovedReason();
		if (SUCCEEDED(reason)) return true;

		static bool s_logged = false;
		if (!s_logged)
		{
			s_logged = true;
			char msg[256];
			std::snprintf(msg, sizeof(msg),
				"[ImGuiManager] D3D12 device removed (reason=0x%08X). ImGui texture upload skipped.\n"
				"  0x887A0006=HUNG 0x887A0005=REMOVED 0x887A0007=RESET 0x887A0020=DRIVER_INTERNAL 0x8007000E=OUT_OF_MEMORY\n",
				static_cast<unsigned>(reason));
			::OutputDebugStringA(msg);
		}
		return false;
	}

	// FontAtlas Textureの作成/更新サイズを出力ウィンドウへ記録する(サイズが変わった時だけ)。
	// FPS低下やUpload Buffer確保失敗がFontAtlas肥大によるものかを判断する材料にする。
	void LogPendingImGuiTextureWork(ImDrawData* drawData)
	{
		if (!drawData || !drawData->Textures) return;
		static int s_lastLoggedW = 0;
		static int s_lastLoggedH = 0;
		static int s_updateCount = 0;
		for (ImTextureData* tex : *drawData->Textures)
		{
			if (!tex || tex->Status == ImTextureStatus_OK || tex->Status == ImTextureStatus_Destroyed) continue;
			++s_updateCount;
			if (tex->Status == ImTextureStatus_WantCreate && (tex->Width != s_lastLoggedW || tex->Height != s_lastLoggedH))
			{
				s_lastLoggedW = tex->Width;
				s_lastLoggedH = tex->Height;
				char msg[192];
				std::snprintf(msg, sizeof(msg),
					"[ImGuiManager] FontAtlas texture create %dx%d (%.1f MB), textures=%d, updates so far=%d\n",
					tex->Width, tex->Height,
					static_cast<double>(tex->Width) * tex->Height * 4.0 / (1024.0 * 1024.0),
					drawData->Textures->Size, s_updateCount);
				::OutputDebugStringA(msg);
			}
		}
	}

	bool IsImGuiDx12TextureUploadUnsafeThisFrame(bool playMode)
	{
		// ImGui 1.92+ の DX12 backend は RenderDrawData() の先頭で
		// FontAtlasなどのTexture作成/更新/破棄を処理する。
		// 特に既存FontAtlasへの WantUpdates は backend 内部で一時CommandListを作り、
		// ResourceBarrier/CopyTextureRegion/Wait を即時実行する。
		// Play開始直後・Scene差し替え直後・本編Upload中にこれが重なると、
		// DX12 DebugLayer が ImGui_ImplDX12_UpdateTexture() 内で __debugbreak することがある。
		bool unsafe = false;

		SceneManager& sceneManager = SceneManager::Instance();
		if (sceneManager.IsSceneResourceMutationInProgress())
		{
			unsafe = true;
		}

		// 本編側のUpload command list/batchが開いている間も、ImGui側の即時Texture更新を混ぜない。
		// 同じCommandQueueへ別の即時CommandListを割り込ませると、フォントTextureの状態遷移や
		// descriptor破棄タイミングが本編のリソース生成/破棄とぶつかりやすい。
		Dx12Device& dx12 = Dx12Device::Instance();
		if (dx12.IsUploadBatchActive() || dx12.GetUploadCmdListIfOpen() != nullptr)
		{
			unsafe = true;
		}

		// Scene本体の差し替え直後は、前Sceneの遅延破棄/descriptor解放と
		// 新SceneのUploadが数フレーム残ることがある。2フレームでは足りない環境があったため長めに待つ。
		static constexpr uint64_t kInvalidSceneSerial = ~uint64_t{ 0 };
		static uint64_t s_seenSceneSerial = kInvalidSceneSerial;
		static int s_sceneChangeCooldownFrames = 0;
		const uint64_t serial = sceneManager.GetSceneChangeSerial();
		if (s_seenSceneSerial == kInvalidSceneSerial)
		{
			s_seenSceneSerial = serial;
		}
		else if (serial != s_seenSceneSerial)
		{
			s_seenSceneSerial = serial;
			s_sceneChangeCooldownFrames = 8;
		}

		if (s_sceneChangeCooldownFrames > 0)
		{
			--s_sceneChangeCooldownFrames;
			unsafe = true;
		}

		// Play切替直後は、Editor/Scene/RuntimeFont/StringRender が同じフレームで状態を作り直す。
		// ここで動的FontAtlas更新を走らせると灰色画面のままUpdateTextureで止まることがある。
		static bool s_hasPlayMode = false;
		static bool s_prevPlayMode = false;
		static int s_playModeCooldownFrames = 0;
		if (!s_hasPlayMode)
		{
			s_hasPlayMode = true;
			s_prevPlayMode = playMode;
		}
		else if (s_prevPlayMode != playMode)
		{
			s_prevPlayMode = playMode;
			s_playModeCooldownFrames = 12;
		}

		if (s_playModeCooldownFrames > 0)
		{
			--s_playModeCooldownFrames;
			unsafe = true;
		}

		// Play中ずっと延期すると、新しい文字は未アップロード領域を、FontAtlas拡張後は
		// 旧Textureを参照して描かれ、UI全体の文字が崩れる。Play中も切替直後以外は通常どおり更新する。

		return unsafe;
	}

	struct ImDrawCmdTexturePatch
	{
		ImDrawCmd* cmd = nullptr;
		ImTextureRef originalTexRef{};
	};

	ImTextureID FindFallbackReadyImGuiTextureID(ImDrawData* drawData)
	{
		// ImDrawCmd::GetTexID() は TexRef._TexData が未アップロード(TexID Invalid)だと assert する。
		// Scene切替中に新しいFontAtlasページの生成だけ延期した場合は、直前まで使えていた
		// OKなTextureIDへ一時的に差し替えて、Editor全体を消さずに同じフレームで描画する。
		static ImTextureID s_lastReadyTextureID = ImTextureID_Invalid;

		if (drawData && drawData->Textures)
		{
			for (ImTextureData* tex : *drawData->Textures)
			{
				if (tex && tex->Status == ImTextureStatus_OK && tex->TexID != ImTextureID_Invalid)
				{
					s_lastReadyTextureID = tex->TexID;
				}
			}
		}

		ImFontAtlas* atlas = ImGui::GetIO().Fonts;
		if (atlas && atlas->TexRef._TexData &&
			atlas->TexRef._TexData->Status == ImTextureStatus_OK &&
			atlas->TexRef._TexData->TexID != ImTextureID_Invalid)
		{
			s_lastReadyTextureID = atlas->TexRef._TexData->TexID;
		}
		else if (atlas && atlas->TexRef._TexID != ImTextureID_Invalid)
		{
			s_lastReadyTextureID = atlas->TexRef._TexID;
		}

		return s_lastReadyTextureID;
	}

	bool PatchUnreadyDrawCmdTextureRefs(ImDrawData* drawData, std::vector<ImDrawCmdTexturePatch>& patches)
	{
		patches.clear();
		if (!drawData) return true;

		const ImTextureID fallbackTexID = FindFallbackReadyImGuiTextureID(drawData);
		bool foundUnready = false;

		for (int listIndex = 0; listIndex < drawData->CmdListsCount; ++listIndex)
		{
			ImDrawList* drawList = drawData->CmdLists[listIndex];
			if (!drawList) continue;

			for (int cmdIndex = 0; cmdIndex < drawList->CmdBuffer.Size; ++cmdIndex)
			{
				ImDrawCmd& drawCmd = drawList->CmdBuffer[cmdIndex];
				if (drawCmd.UserCallback)
				{
					continue;
				}

				const ImTextureData* texData = drawCmd.TexRef._TexData;
				if (!texData || texData->TexID != ImTextureID_Invalid)
				{
					continue;
				}

				foundUnready = true;
				if (fallbackTexID == ImTextureID_Invalid)
				{
					continue;
				}

				ImDrawCmdTexturePatch patch{};
				patch.cmd = &drawCmd;
				patch.originalTexRef = drawCmd.TexRef;
				patches.push_back(patch);

				// ImTextureRef(ImTextureID) にすると _TexData を経由しないため、
				// GetTexID() の未アップロードTexture assertを踏まない。
				drawCmd.TexRef = ImTextureRef(fallbackTexID);
			}
		}

		// 未準備Textureがあるのに代替Textureが一度も作れていない場合だけ、
		// 起動直後などの例外ケースとして描画スキップを許可する。
		return !foundUnready || fallbackTexID != ImTextureID_Invalid;
	}

	void RestorePatchedDrawCmdTextureRefs(const std::vector<ImDrawCmdTexturePatch>& patches)
	{
		for (const ImDrawCmdTexturePatch& patch : patches)
		{
			if (patch.cmd)
			{
				patch.cmd->TexRef = patch.originalTexRef;
			}
		}
	}

	bool DeferUnsafeTextureUpdates(ImDrawData* drawData, ImVector<ImTextureData*>& filteredTextures, ImVector<ImTextureData*>*& restoreTextures, bool deferTextureUpdates)
	{
		restoreTextures = nullptr;
		filteredTextures.clear();

		if (!drawData || !drawData->Textures || !deferTextureUpdates)
		{
			return false;
		}

		bool deferred = false;
		for (ImTextureData* tex : *drawData->Textures)
		{
			if (!tex)
			{
				deferred = true;
				continue;
			}

			// OKのTextureだけbackendに渡す。WantCreate/WantUpdates/WantDestroyは
			// Play解除後、Scene切替完了後、本編Upload完了後の安全なフレームで処理させる。
			// ここで WantUpdates を通すと ImGui_ImplDX12_UpdateTexture() 内の
			// ResourceBarrier/CopyTextureRegion で __debugbreak することがある。
			if (tex->Status != ImTextureStatus_OK)
			{
				deferred = true;
				continue;
			}

			filteredTextures.push_back(tex);
		}

		if (!deferred)
		{
			return false;
		}

		restoreTextures = drawData->Textures;
		drawData->Textures = &filteredTextures;
		return true;
	}
#endif

#if defined(_WIN32)
	void SetOsCursorVisible(bool visible)
	{
		// ShowCursor は内部カウンタ式なので、状態が確実に見える/隠れるまで寄せる。
		if (visible)
		{
			while (::ShowCursor(TRUE) < 0) {}
		}
		else
		{
			while (::ShowCursor(FALSE) >= 0) {}
		}
	}

	bool BuildClientClipRect(HWND hWnd, RECT& outRect, POINT& outCenter)
	{
		RECT client{};
		if (!hWnd || !::GetClientRect(hWnd, &client))
		{
			return false;
		}
		if (client.right <= client.left || client.bottom <= client.top)
		{
			return false;
		}

		POINT lt{ client.left, client.top };
		POINT rb{ client.right, client.bottom };
		if (!::ClientToScreen(hWnd, &lt) || !::ClientToScreen(hWnd, &rb))
		{
			return false;
		}

		outRect.left = lt.x;
		outRect.top = lt.y;
		outRect.right = rb.x;
		outRect.bottom = rb.y;
		outCenter.x = (outRect.left + outRect.right) / 2;
		outCenter.y = (outRect.top + outRect.bottom) / 2;
		return true;
	}

	bool IsForegroundWindow(HWND hWnd)
	{
		return hWnd && (::GetForegroundWindow() == hWnd);
	}
#endif
}

#if defined(_WIN32)
#include <Windows.h>
#include <string>

static bool FileExistsW(const wchar_t* path)
{
	const DWORD a = GetFileAttributesW(path);
	return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static std::wstring GetWindowsFontPath(const wchar_t* filename)
{
	wchar_t winDir[MAX_PATH]{};
	if (GetWindowsDirectoryW(winDir, MAX_PATH) == 0)
		return std::wstring();
	std::wstring p = winDir;
	p += L"\\Fonts\\";
	p += filename;
	return p;
}


// レンダラー初期化前に日本語対応フォントを読み込む。
// 重要: ここでは io.Fonts->Build() を呼ばない。DX12 バックエンドが後で構築・アップロードする。
static void LoadJapaneseFontIfPossible()
{
	ImGuiIO& io = ImGui::GetIO();
	const ImWchar* ranges = GetEditorFullJapaneseGlyphRanges();

	const wchar_t* candidates[] = {
		L"meiryo.ttc",
		L"YuGothR.ttc",
		L"yugothr.ttc",
		L"msgothic.ttc",
		L"msmincho.ttc",
	};

	for (const wchar_t* f : candidates)
	{
		std::wstring full = GetWindowsFontPath(f);
		if (!full.empty() && FileExistsW(full.c_str()))
		{
			const std::string u8path = Win32PathUtils::WideToUtf8Path(full);
			ImFont* font = io.Fonts->AddFontFromFileTTF(u8path.c_str(), kJapaneseUiFontSize, nullptr, ranges);
			if (font)
			{
				io.FontDefault = font;
				// ImGui 1.92+ は使われた文字だけを実際の表示サイズ(FontScaleDpi込み)で動的にBakeする。
				// 以前はCJK約2万字を18px固定で先読みしていたが、DPI拡大時は表示サイズと一致せず無駄になり、
				// FontAtlasが巨大化してImGui_ImplDX12_UpdateTexture()のUpload Buffer確保失敗(assert)の原因になった。
				return;
			}
		}
	}
}
#endif


#include "Framework/Runtime/RuntimeFontManager.h"

#if defined(_WIN32)
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(
	HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
#endif

bool ImGuiManager::Init(HWND hWnd, ID3D12Device* device)
{
	if (m_initialized) return true;

	m_hWnd = hWnd;

	// Runtime 側から FreeCamera の一時停止を要求できるよう、受け手を登録する（Shutdown の ClearEditorState で外れる）。
	// Runtime 側が使う選択/Undo/ピックなどのエディタ機能を EditorBridge へ登録する。
	EditorBridgeRegistration::Install();

	EditorRuntimeState::SetFreeCameraSuppressionHandler([](bool suppressed)
		{
			ImGuiManager::Instance().SetEditorFreeCameraSuppressedByExternalPreview(suppressed);
		});

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuizmo::SetImGuiContext(ImGui::GetCurrentContext());
	ImGui::StyleColorsDark();

	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
	io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

#if defined(_WIN32)
	LoadJapaneseFontIfPossible();
#endif

#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
	// 既定(8192x8192)ではFontAtlasが最大256MBまで育ち、作り直しのたびに同サイズのUpload Bufferも要求する。
	// 4096x4096(64MB)を上限にし、満杯時は使われていないBakeを捨てて詰め直させる。
	io.Fonts->TexMaxWidth = 4096;
	io.Fonts->TexMaxHeight = 4096;
	// 既定(512x128)から始めると、文字が増えるたびに倍々で広がり、そのたびにアトラス全体を作り直して送り直す。
	// ゲームの文字は 2048x2048 に収まるので最初からこの大きさで作り、ステージ開始演出の最初のフレームなど
	// プレイ中に広がって数十msの作り直しが起きないようにする（16MB、起動時に1回だけ）。
	io.Fonts->TexMinWidth = 2048;
	io.Fonts->TexMinHeight = 2048;
#endif

	// アプリは DPI 対応（実ピクセルで描く）なので、エディタの文字と部品は DPI に合わせて拡大し、
	// 今までと同じ見た目の大きさに保つ。
	{
		const UINT dpi = hWnd ? ::GetDpiForWindow(hWnd) : ::GetDpiForSystem();
		const float dpiScale = dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f;
		if (dpiScale > 1.01f)
		{
			ImGuiStyle& style = ImGui::GetStyle();
			style.ScaleAllSizes(dpiScale);
			style.FontScaleDpi = dpiScale;
		}
	}

	if (!ImGui_ImplWin32_Init(hWnd))
		return false;

	// ImGui 1.92+ の DX12 バックエンドでは InitInfo API を使うことで RendererHasTextures が有効になる。
	// 旧式の ImGui_ImplDX12_Init() ではフォントアトラス周りの assert に当たる場合がある。
	ImGui_ImplDX12_InitInfo init_info;
	init_info.Device = device;
	init_info.CommandQueue = Dx12Device::Instance().GetCommandQueue();
	init_info.NumFramesInFlight = 3;
	init_info.RTVFormat = Dx12Device::Instance().GetBackBufferFormat();
	init_info.DSVFormat = DXGI_FORMAT_D32_FLOAT;
	init_info.SrvDescriptorHeap = gSrvAllocator.GetHeap();
	init_info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* out_cpu, D3D12_GPU_DESCRIPTOR_HANDLE* out_gpu)
		{
			const UINT index = gSrvAllocator.Allocate();
			*out_cpu = gSrvAllocator.GetCpuHandle(index);
			*out_gpu = gSrvAllocator.GetGpuHandle(index);
		};
	init_info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu)
		{
			(void)gpu;
			const UINT inc = info->Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
			const D3D12_CPU_DESCRIPTOR_HANDLE base = info->SrvDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
			const UINT index = (UINT)((cpu.ptr - base.ptr) / inc);
			gSrvAllocator.Free(index);
		};

	if (!ImGui_ImplDX12_Init(&init_info))
		return false;

	m_initialized = true;



	// デバッグ表示。
	m_editorManager = std::make_shared<EditorManager>();
	m_editorManager->Init();


	return true;
}

void ImGuiManager::Shutdown()
{
	if (!m_initialized) return;

	// エディタが居なくなるので、基盤へ公開していた状態と通知の受け手を外す。
	EngineEvents::ClearListeners();
	EditorRuntimeState::ClearEditorState();
	EditorBridgeRegistration::Uninstall();

	ReleaseRelativeMouseForPlay();

	// RuntimeFontManager keeps FontDataOwnedByAtlas=false source buffers alive for
	// Dear ImGui's dynamic font bake. Release them only after the context/font atlas is gone.
	ImGui_ImplDX12_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();
	RuntimeFontManager::Instance().Clear();

	m_initialized = false;
	m_hWnd = nullptr;
}

void ImGuiManager::BeginFrame(bool enableDocking)
{
	if (!m_initialized) return;

	// F1非表示中でも当たり判定線などのForegroundDrawList描画のために
	// ImGuiフレーム自体は開始する。ただし通常のEditor/Debugウィンドウは作らせない。
	m_editorUiFrameVisible = enableDocking;
	EditorRuntimeState::PublishEditorUiFrameVisible(enableDocking);

	// cmp_StringRenderなどが要求したランタイムフォントは、
	// ImGui::NewFrame() より前に読み込む。フレーム中にAddFontすると
	// FontAtlas locked assertの原因になる。
	// RuntimeFontManager は ImGui::NewFrame() 前だけで AddFont する。
	// ここを Scene切替中 / Upload中 で止めると、Play初回に cmp_StringRender が
	// default font待ちのままになり、StringRender用FontAtlas Textureも作られず文字が消える。
	// AddFont 自体はCPU側処理なので毎フレームここで通し、DX12 backend への Texture 更新だけを
	// RenderDrawData() 側で延期する。
	RuntimeFontManager::Instance().ProcessPendingBeforeNewFrame();
	LockDefaultFontBakedSizesOnce();

	ImGui_ImplDX12_NewFrame();
	ImGui_ImplWin32_NewFrame();
	ImGui::NewFrame();
	ImGuizmo::BeginFrame();
	if (enableDocking)
	{
		CreateDocking();
	}

}

void ImGuiManager::EndFrame(ID3D12GraphicsCommandList* cmd)
{
	if (!m_initialized) return;

	ImGui::Render();
	// ステージ画像の撮影中は ImGui（スキップ案内などの重ね表示）も写さない。
	if (Dx12Device::Instance().IsCaptureHideUi()) return;
	RenderDrawData(cmd);
}

void ImGuiManager::RenderDrawData(ID3D12GraphicsCommandList* cmd)
{
	if (!m_initialized) return;
	if (!cmd) return;

	ImDrawData* drawData = ImGui::GetDrawData();
	if (!drawData) return;

#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
	if (!IsD3D12DeviceAlive_ImGui()) return;
	LogPendingImGuiTextureWork(drawData);

	ImVector<ImTextureData*> filteredTextures;
	ImVector<ImTextureData*>* restoreTextures = nullptr;
	std::vector<ImDrawCmdTexturePatch> patchedTextureRefs;
	// ImGui 1.92+ は文字やサイズが増えた時に FontAtlas Texture を後から更新する。
	// このプロジェクトでは本編RT/Scene切替/RuntimeFont/StringRenderも同じDX12 queueとdescriptor heapを使うため、
	// backend の ImGui_ImplDX12_UpdateTexture() を通常フレーム中に走らせると、時間差で__debugbreakしたり、
	// 灰色/黒画面のまま固まる原因になる。
	//
	// Scene切替/Upload中/Play中など一時的に危険なフレームだけ延期し、安全なフレームでは必ずbackendへ渡す。
	// 以前は「OKなTextureが1枚でもあれば常に延期」していたため、後から入力した文字(Entity名の「木」等)の
	// グリフがGPUへ一度も届かず、空白や別グリフ("_い_"のような表示)に化けていた。
	const bool transientUnsafe = IsImGuiDx12TextureUploadUnsafeThisFrame(GetPlayMode());
	const bool deferTextureUpdates = transientUnsafe;

	if (deferTextureUpdates && !PatchUnreadyDrawCmdTextureRefs(drawData, patchedTextureRefs))
	{
		return;
	}
	const bool textureListFiltered = DeferUnsafeTextureUpdates(drawData, filteredTextures, restoreTextures, deferTextureUpdates);
#endif

	// ImGui 用 SRV ヒープをバインドし、構築済み描画データを現在のレンダーターゲットへ描画する。
	Dx12Device::Instance().BindCbvSrvUavHeap(cmd, gSrvAllocator.GetHeap());
	ImGui_ImplDX12_RenderDrawData(drawData, cmd);

#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
	RestorePatchedDrawCmdTextureRefs(patchedTextureRefs);
	if (textureListFiltered && restoreTextures)
	{
		drawData->Textures = restoreTextures;
	}
#endif
}


bool ImGuiManager::WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (!m_initialized) return false;

	// 実行モード ⇔ エディタ 切り替えキー（Ctrl+Shift+F1）をメッセージでも拾う。
	// キーリピート（lParam bit30）は無視する。修飾キーはこのメッセージ時点の状態（GetKeyState）で見る。
	if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && wParam == VK_F1 && (lParam & (1 << 30)) == 0 &&
		(::GetKeyState(VK_CONTROL) & 0x8000) != 0 && (::GetKeyState(VK_SHIFT) & 0x8000) != 0 && m_editorManager)
	{
		m_editorManager->NotifyGameModeToggleKeyMessage();
	}

	// UIを非表示にしている時やPlay中でも、ImGui側のMouseDelta/MouseWheelは更新する。
	// ただし、その入力をアプリ側から奪わないように handled は false で返す。
	// 一部のタッチパッド2本指スクロールは WM_MOUSEWHEEL ではなく WM_POINTERWHEEL 系で来る。
	// Win32 backend が拾わなかった場合だけ ImGuiIO::MouseWheel に流す。
	const bool handledByImGui = ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam);
	if (!handledByImGui)
	{
		FeedPointerWheelToImGui(msg, wParam);
	}
	if (!GetEditorUiVisible() || GetPlayMode())
	{
		return false;
	}

	return handledByImGui;
}


void ImGuiManager::CreateDocking()
{
	// ドッキング用にビューポート全体をドックスペース化する。ドッキング対応版 ImGui が必要。
	ImGuiIO& io = ImGui::GetIO();
	if (io.ConfigFlags & ImGuiConfigFlags_DockingEnable)
	{
		ImGuiViewport* viewport = ImGui::GetMainViewport();
		// 0 ではない安定した ID を使う。ID=0 は内部処理やレイアウトの不安定化につながることがある。
		// PassthruCentralNode を付けないと、Gameウィンドウが一時的に作られなかったフレームで
		// DockSpace の背景だけが全画面に描かれ、実行画面が灰色に見える。
		const ImGuiDockNodeFlags dockFlags = ImGuiDockNodeFlags_PassthruCentralNode;
		ImGui::DockSpaceOverViewport(ImGui::GetID("MainDockSpace"), viewport, dockFlags);
	}
}

void ImGuiManager::Update()
{
	if (!m_initialized || !m_editorManager) return;

#if defined(IMGUI_VERSION_NUM) && (IMGUI_VERSION_NUM >= 19200)
	// Scene更新より前に、前フレームで要求されたStringRender用フォントを読み込む。
	// SceneResourceMutation / UploadBatch を理由にここで止めると、Play初回の文字が
	// いつまでも pending のままになり、string が出ない原因になる。
	// DX12 の Texture作成/更新は RenderDrawData() で別途ガードしているため、
	// CPU側の AddFont は NewFrame 前に必ず処理する。
	RuntimeFontManager::Instance().ProcessPendingBeforeNewFrame();
#endif

	m_editorManager->Update();
	if (!m_editorManager->IsPlayMode())
	{
		ReleaseRelativeMouseForPlay();
	}
}


void ImGuiManager::PreDraw()
{
	if (!m_initialized || !m_editorManager) return;
	m_editorManager->PreDraw();
}


void ImGuiManager::Editor_Draw(ID3D12GraphicsCommandList* cmd)
{
	if (!m_initialized || !m_editorManager) return;
	m_editorManager->Editor_Draw(cmd);
}

void ImGuiManager::SetRenderTechUiCallback(std::function<void()> callback)
{
	m_renderTechUiCallback = std::move(callback);
}

void ImGuiManager::DrawRenderTechUi()
{
	if (m_renderTechUiCallback)
	{
		m_renderTechUiCallback();
	}
}


bool ImGuiManager::CaptureRelativeMouseForPlay(float& outDeltaX, float& outDeltaY, bool hideCursor)
{
	outDeltaX = 0.0f;
	outDeltaY = 0.0f;

#if !defined(_WIN32)
	(void)hideCursor;
	return false;
#else
	if (!m_initialized || !m_hWnd || !GetPlayMode())
	{
		ReleaseRelativeMouseForPlay();
		return false;
	}

	// アプリが非アクティブの時はOSカーソルを返す。Alt+Tab後の閉じ込めを防ぐ。
	if (!IsForegroundWindow(m_hWnd))
	{
		ReleaseRelativeMouseForPlay();
		return false;
	}

	RECT clipRect{};
	POINT center{};
	if (!BuildClientClipRect(m_hWnd, clipRect, center))
	{
		ReleaseRelativeMouseForPlay();
		return false;
	}

	::ClipCursor(&clipRect);
	if (hideCursor && !m_relativeMouseHidden)
	{
		SetOsCursorVisible(false);
		m_relativeMouseHidden = true;
	}

	if (!m_relativeMouseLocked)
	{
		m_relativeMouseLocked = true;
		m_relativeMouseFirstFrame = true;
		::SetCursorPos(center.x, center.y);
		return true;
	}

	POINT cursor{};
	if (!::GetCursorPos(&cursor))
	{
		::SetCursorPos(center.x, center.y);
		return true;
	}

	if (m_relativeMouseFirstFrame)
	{
		m_relativeMouseFirstFrame = false;
		::SetCursorPos(center.x, center.y);
		return true;
	}

	outDeltaX = static_cast<float>(cursor.x - center.x);
	outDeltaY = static_cast<float>(cursor.y - center.y);
	::SetCursorPos(center.x, center.y);
	return true;
#endif
}

void ImGuiManager::ReleaseRelativeMouseForPlay()
{
#if defined(_WIN32)
	if (m_relativeMouseLocked)
	{
		::ClipCursor(nullptr);
		m_relativeMouseLocked = false;
		m_relativeMouseFirstFrame = true;
	}
	if (m_relativeMouseHidden)
	{
		SetOsCursorVisible(true);
		m_relativeMouseHidden = false;
	}
#endif
}

void ImGuiManager::SetEditorFreeCameraSuppressedByExternalPreview(bool suppressed)
{
	if (!m_editorManager) return;
	m_editorManager->SetFreeCameraSuppressedByExternalPreview(suppressed);
}

bool ImGuiManager::IsEditorFreeCameraSuppressedByExternalPreview() const
{
	return m_editorManager && m_editorManager->IsFreeCameraSuppressedByExternalPreview();
}



void ImGuiManager::SetEditorUiVisible(bool visible)
{
	if (m_editorManager) m_editorManager->SetEditorUiVisibleState(visible);
}

bool ImGuiManager::StopPlayMode()
{
	return m_editorManager ? m_editorManager->StopPlayMode() : false;
}

bool ImGuiManager::StartPlayMode()
{
	return m_editorManager ? m_editorManager->StartPlayMode() : false;
}

bool ImGuiManager::EnterGameMode(bool allowEditorHotkey)
{
	if (!m_editorManager) return false;
	m_editorManager->SetGameModeEditorHotkeyAllowed(allowEditorHotkey);
	return m_editorManager->EnterGameMode();
}

void ImGuiManager::ExitGameModeToEditor()
{
	if (m_editorManager) m_editorManager->ExitGameModeToEditor();
}

bool ImGuiManager::IsGameMode() const
{
	return m_editorManager && m_editorManager->IsGameMode();
}

ImGuiManager& ImGuiManager::Instance()
{
	static ImGuiManager instance;
	return instance;
}
